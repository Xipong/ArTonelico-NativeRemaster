#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>

namespace at1::input {
// Native action identities. The source-controller encoding exists only in
// source_buttons(), at the original game's frame boundary.
enum class Action : std::uint8_t {
    up, down, left, right, left_up, left_down, left_left, left_right,
    right_up, right_down, right_left, right_right,
    cancel, confirm, square, triangle, l1, r1, l2, r2, l3, r3, start, select,
    help, menu, skip_movie, count
};
enum class Source : std::uint8_t { desktop, controller, automation, pointer, navigation, count };
enum class Edge : std::uint8_t { press, release, reset, reset_all };
struct Event {
    Action action{};
    Edge edge{};
    Source source{};
    std::uint8_t port{};
    std::uint64_t sequence{};
    std::uint32_t timestamp{};
};
constexpr std::uint32_t bit(Action action) {
    return unsigned(action) < unsigned(Action::count) ? 1u << unsigned(action) : 0;
}
// Original controller-port bit order, shared by keyboard projection, controller
// polling and recorded input. Stick directions and host-only intents have no bit.
inline constexpr std::array<Action,16> pad_actions{
    Action::select, Action::l3, Action::r3, Action::start,
    Action::up, Action::right, Action::down, Action::left,
    Action::l2, Action::r2, Action::l1, Action::r1,
    Action::triangle, Action::confirm, Action::cancel, Action::square
};
constexpr std::uint16_t source_buttons(std::uint32_t actions) {
    std::uint16_t buttons = 0;
    for (unsigned i = 0; i < pad_actions.size(); ++i)
        if (actions & bit(pad_actions[i])) buttons |= 1u << i;
    return buttons;
}
constexpr std::uint32_t native_actions(std::uint16_t buttons) {
    std::uint32_t actions = 0;
    while (buttons) {
        actions |= bit(pad_actions[std::countr_zero(buttons)]);
        buttons &= buttons - 1;
    }
    return actions;
}

// An ordered, bounded stream, shared by all device adapters. No SDL, clock,
// guest memory, or consumer-side edge reconstruction is required.
template<std::size_t Capacity=512> class Timeline {
public:
    static_assert(Capacity>=2);
    struct Frame {
        std::array<std::uint32_t,2> down{}, pressed{}, released{};
        std::array<Event,Capacity+1> events{};
        std::size_t count{};
        std::uint64_t overflow_count{};
        // An original controller can expose one state per simulation tick.
        // Native consumers retain every edge, including a tap within that tick.
        std::uint16_t buttons(unsigned port) const {
            return port<2 ? source_buttons(down[port]|pressed[port]) : 0;
        }
    };
    bool submit(Event event) {
        if(event.edge==Edge::reset_all) { reset_all(event.timestamp); return true; }
        if (event.port>=2 || unsigned(event.edge)>unsigned(Edge::reset) || unsigned(event.source)>=unsigned(Source::count) ||
            (event.edge!=Edge::reset && !bit(event.action))) return false;
        auto &held=producer_[unsigned(event.source)][event.port];
        const auto mask=bit(event.action);
        if (event.edge!=Edge::reset) {
            const bool down=(held&mask)!=0;
            if (down==(event.edge==Edge::press)) return false;
        }
        if (size_==Capacity) {
            // Never silently drop a release. Retire the whole pending batch and
            // neutralize all owners; subsequent fresh edges can resume input.
            reset_all(event.timestamp);
            ++overflow_count_;
            return false;
        }
        if (event.edge==Edge::reset) held=0;
        else if (event.edge==Edge::press) held|=mask;
        else held&=~mask;
        event.sequence=++sequence_;
        pending_[size_++]=event;
        return true;
    }
    void replace(Source source,unsigned port,std::uint32_t actions,std::uint32_t time=0) {
        if (port>=2 || unsigned(source)>=unsigned(Source::count)) return;
        const auto changed=producer_[unsigned(source)][port]^actions;
        for (unsigned i=0;i<unsigned(Action::count);++i) if(changed&(1u<<i))
            if(!submit({Action(i),(actions&(1u<<i))?Edge::press:Edge::release,source,std::uint8_t(port),0,time})) return;
    }
    void revoke(Source source,unsigned port,std::uint32_t time=0) {
        if (port>=2 || unsigned(source)>=unsigned(Source::count)) return;
        // A focus/menu/disconnect boundary invalidates even a completed tap
        // which the simulation has not yet consumed.
        std::size_t keep=0;
        const auto before=size_;
        for(std::size_t i=0;i<size_;++i)
            if(pending_[i].source!=source || pending_[i].port!=port) pending_[keep++]=pending_[i];
        size_=keep;
        if(before==keep && !producer_[unsigned(source)][port] && !consumer_[unsigned(source)][port])return;
        submit({Action{},Edge::reset,source,std::uint8_t(port),0,time});
    }
    void reset_all(std::uint32_t time=0) {
        size_=0; producer_={};
        // A reset is a stream barrier, not a synthetic button press. Keep the
        // old consumer state until latch() can expose its release edges.
        reset_pending_=true; reset_timestamp_=time; reset_sequence_=++sequence_;
    }
    Frame latch() {
        Frame frame;
        frame.overflow_count=overflow_count_;
        if(reset_pending_) {
            for(unsigned p=0;p<2;++p) frame.released[p]=aggregate(p);
            consumer_={}; reset_pending_=false;
            frame.events[frame.count++]={Action{},Edge::reset_all,Source::automation,0,reset_sequence_,reset_timestamp_};
        }
        for(std::size_t i=0;i<size_;++i) {
            const auto &event=pending_[i];
            const auto before=aggregate(event.port);
            auto &held=consumer_[unsigned(event.source)][event.port];
            if(event.edge==Edge::reset) held=0;
            else if(event.edge==Edge::press) held|=bit(event.action);
            else held&=~bit(event.action);
            const auto after=aggregate(event.port);
            frame.pressed[event.port]|=after&~before;
            frame.released[event.port]|=before&~after;
            // The barrier occupies one slot only when the pending queue was
            // cleared. A full subsequent batch still fits the fixed frame.
            frame.events[frame.count++]=event;
        }
        size_=0;
        for(unsigned p=0;p<2;++p) frame.down[p]=aggregate(p);
        return frame;
    }
    std::uint32_t held(Source source,unsigned port) const {
        return port<2 && unsigned(source)<unsigned(Source::count) ? producer_[unsigned(source)][port] : 0;
    }
private:
    std::uint32_t aggregate(unsigned port) const {
        std::uint32_t out=0;
        for(const auto &source:consumer_) out|=source[port];
        return out;
    }
    std::array<std::array<std::uint32_t,2>,unsigned(Source::count)> producer_{},consumer_{};
    std::array<Event,Capacity> pending_{};
    std::size_t size_{};
    std::uint64_t sequence_{},overflow_count_{},reset_sequence_{};
    std::uint32_t reset_timestamp_{};
    bool reset_pending_{};
};
using Frame=Timeline<>::Frame;
} // namespace at1::input
