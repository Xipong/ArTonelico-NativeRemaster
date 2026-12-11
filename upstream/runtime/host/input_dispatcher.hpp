#pragma once
#include "at1_input_events.hpp"
#include "native_action_state.hpp"
#include "native_input_protocol.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <functional>

namespace at1_host_input {
using Action=at1::input::Action;
using Edge=at1::input::Edge;
using Source=at1::input::Source;
enum class Target { game, menu, pointer };
struct RoutedAction {
    at1::input::Event event{};
    Target target{Target::game};
    bool repeat{};
    desktop_input::PointerDispatch pointer{};
    bool device_activity{true};
};

// Owns physical-to-semantic resolution, the ordered action stream, revocation
// barriers and final target dispatch. SDL adapters publish edges; consumers
// implement effects only. The game sink transfers accepted events to its
// frame-boundary timeline, independently of the presentation rate.
class InputDispatcher {
public:
    struct Sinks {
        std::function<void(const RoutedAction &)> menu;
        std::function<bool(const desktop_input::PointerDispatch &)> pointer;
        std::function<void(Source, unsigned)> reset;
        std::function<void(const at1::input::Event &)> game;
        std::function<void(Source, unsigned)> activity;
    };

    // A menu callback can revoke the remainder of the batch. Pop-before-call
    // preserves that barrier for every target, including pointer commands.
    void dispatch(const Sinks &sinks) {
        drain([&](const RoutedAction &action) {
            const auto &event=action.event;
            switch(action.target) {
            case Target::menu:
                if(!sinks.menu)return;
                sinks.menu(action);
                break;
            case Target::pointer:
                if(!sinks.pointer || !sinks.pointer(action.pointer))return;
                break;
            case Target::game:
                if(event.edge==Edge::reset) {
                    if(!sinks.reset)return;
                    sinks.reset(event.source,event.port);
                } else {
                    if(!sinks.game)return;
                    sinks.game(event);
                }
                break;
            }
            if(action.device_activity && event.edge==Edge::press && event.port==0 && sinks.activity)
                sinks.activity(event.source,event.port);
        });
    }

    void revoke_gameplay(std::uint32_t time=0) {
        for(unsigned port=0;port<2;++port) {
            revoke(Source::desktop,port,time);
            revoke(Source::pointer,port,time);
            revoke(Source::controller,port,time);
        }
    }

    static_assert(unsigned(Action::skip_movie)==keymap::ActionCount);
    explicit InputDispatcher(int movie_skip_key=0):movie_skip_key_(movie_skip_key){}
    bool desktop(const keymap::Config &config,int input,bool down,std::uint32_t time=0) {
        if(input<=0 || input>=desktop_input::kInputCount) return false;
        if(input==desktop_input::kPointerConfirm || input==desktop_input::kPointerCancel) {
            const auto action=input==desktop_input::kPointerConfirm?Action::confirm:Action::cancel;
            auto actions=held_[unsigned(Source::pointer)][0];
            if(down)actions|=at1::input::bit(action);else actions&=~at1::input::bit(action);
            return replace(Source::pointer,0,actions,time);
        }
        desktop_.set(input,down);
        return resolve_desktop(config,time,true);
    }
    bool set_menu_navigation(const keymap::Config &config,bool active,std::uint32_t time=0) {
        if(menu_navigation_==active)return true;
        menu_navigation_=active;
        return resolve_desktop(config,time,false);
    }
    bool cancel_game_menu(std::uint32_t time=0) {
        if(!menu_navigation_)return true;
        const auto actions=held_[unsigned(Source::navigation)][0];
        // One Escape tap belongs to the active menu lease. Holding it across
        // a transition must not synthesize a press in the next scene.
        return replace(Source::navigation,0,actions|at1::input::bit(Action::cancel),time) &&
               replace(Source::navigation,0,actions,time);
    }
    void controller(unsigned port,std::uint16_t buttons,std::uint32_t time=0) {
        replace(Source::controller,port,at1::input::native_actions(buttons),time);
    }
    void menu(Action action,Edge edge,std::uint32_t time=0,bool repeat=false,Source source=Source::desktop) {
        enqueue({{action,edge,source,0,0,time},Target::menu,repeat});
    }
    void pointer(const desktop_input::PointerDispatch &dispatch,std::uint32_t time=0) {
        using P=desktop_input::PointerAction;
        const auto &command=dispatch.command;
        const auto action=command.action==P::cancel?Action::cancel:command.action==P::increment?Action::up:
            command.action==P::decrement?Action::down:
            (command.action==P::position || command.action==P::hover)?Action::count:Action::confirm;
        active_[unsigned(Source::pointer)][0]=true;
        enqueue({{action,Edge::press,Source::pointer,0,0,time},Target::pointer,false,dispatch});
    }
    bool revoke(Source source,unsigned port,std::uint32_t time=0) {
        if(port>=2 || unsigned(source)>=unsigned(Source::count)) return false;
        if(source==Source::desktop) { desktop_.reset(); if(!revoke(Source::navigation,port,time))return false; }
        // A previous reset can still be waiting for delivery to the game.
        // Leave it in place when this owner has received no new input.
        if (!active_[unsigned(source)][port]) return true;
        active_[unsigned(source)][port]=false;
        held_[unsigned(source)][port]=0;
        std::size_t keep=0;
        for(std::size_t i=0;i<size_;++i) {
            const auto &entry=queued(i);
            if((entry.target==Target::game || entry.target==Target::pointer) &&
                entry.event.source==source && entry.event.port==port) continue;
            if(keep!=i) queued(keep)=entry;
            ++keep;
        }
        size_=keep;
        return enqueue({{Action{},Edge::reset,source,std::uint8_t(port),0,time},Target::game});
    }
    template<class Consumer> void drain(Consumer consume) {
        // Consumers may revoke a game owner when a menu event opens a page.
        // Pop before dispatch so those barriers also retire the remaining batch.
        while(size_) {
            const auto event=queue_[head_];
            head_=(head_+1)%queue_.size();
            --size_; consume(event);
        }
    }
    std::uint32_t held(Source source,unsigned port) const {
        return port<2 && unsigned(source)<unsigned(Source::count)?held_[unsigned(source)][port]:0;
    }
private:
    bool resolve_desktop(const keymap::Config &config,std::uint32_t time,bool activity) {
        const auto resolved=desktop_input::resolve_actions(config,desktop_);
        auto actions=std::uint32_t(resolved.down.to_ulong());
        // Space keeps its configured confirm binding. The movie intent is
        // keyboard-only, has no controller bit, and is ignored by other UI.
        if(movie_skip_key_>0 && movie_skip_key_<desktop_input::kInputCount && desktop_.test(movie_skip_key_)) {
            const auto bound=[&](int action){
                const auto &inputs=config.inputs[action];
                return std::find(inputs.begin(),inputs.end(),movie_skip_key_)!=inputs.end();
            };
            bool exclusive=bound(keymap::Circle);
            for(int action=0;exclusive && action<keymap::ActionCount;++action)
                if(action!=keymap::Circle && bound(action))exclusive=false;
            if(exclusive)actions|=at1::input::bit(Action::skip_movie);
        }
        if(menu_navigation_) {
            const auto has=[&](Action action){return (actions&at1::input::bit(action))!=0;};
            const int x=int(has(Action::right)||has(Action::left_right))-int(has(Action::left)||has(Action::left_left));
            const int y=int(has(Action::down)||has(Action::left_down))-int(has(Action::up)||has(Action::left_up));
            std::uint32_t navigation=0;
            if(x)navigation|=at1::input::bit(x<0?Action::left:Action::right);
            if(y)navigation|=at1::input::bit(y<0?Action::up:Action::down);
            // Install the new owner before releasing the old one so an arrow
            // held across a lease transition never gains a synthetic edge.
            // Overflow resets both owners and the physical snapshot; the
            // desktop actions computed before it must not survive that reset.
            if(!replace(Source::navigation,0,navigation,time,activity)) return false;
            actions&=~std::uint32_t(15);
        }
        if(!replace(Source::desktop,0,actions,time,activity)) return false;
        return menu_navigation_ || revoke(Source::navigation,0,time);
    }
    bool replace(Source source,unsigned port,std::uint32_t actions,std::uint32_t time,bool activity=true) {
        if(port>=2) return false;
        auto &held=held_[unsigned(source)][port];
        auto changed = held ^ actions;
        if (!changed) return true;
        held = actions;
        active_[unsigned(source)][port] = true;
        while (changed) {
            const auto action = Action(std::countr_zero(changed));
            const auto edge = (actions & at1::input::bit(action)) ? Edge::press : Edge::release;
            if (!enqueue({{action,edge,source,std::uint8_t(port),0,time},Target::game,false,{},activity})) return false;
            changed &= changed - 1;
        }
        return true;
    }
    RoutedAction &queued(std::size_t offset) { return queue_[(head_+offset)%queue_.size()]; }
    bool enqueue(RoutedAction event) {
        if(size_==queue_.size()) {
            // No lost release and no partial click replay after a consumer stall.
            head_=size_=0; held_={}; active_={}; desktop_.reset();
            for(unsigned s=0;s<unsigned(Source::count);++s)for(unsigned p=0;p<2;++p)
                queue_[size_++]={{{},Edge::reset,Source(s),std::uint8_t(p),++sequence_,event.event.timestamp},Target::game};
            return false;
        }
        event.event.sequence=++sequence_; queued(size_++)=event;
        return true;
    }
    desktop_input::Snapshot desktop_{};
    int movie_skip_key_{};
    bool menu_navigation_{};
    std::array<std::array<std::uint32_t,2>,unsigned(Source::count)> held_{};
    std::array<std::array<bool,2>,unsigned(Source::count)> active_{};
    std::array<RoutedAction,256> queue_{};
    std::size_t head_{},size_{};
    std::uint64_t sequence_{};
};
} // namespace at1_host_input
