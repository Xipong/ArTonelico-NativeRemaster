#pragma once

#include "keymap.hpp"
#include "at1_pointer_trace.hpp"
#include <cstdio>
#include "sdl_input_events.hpp"
#include "desktop_pointer.hpp"
#include "native_input_coordinates.hpp"
#include "native_button_state.hpp"
#include "native_action_state.hpp"
#include "source_pad_projection.hpp"
#include "at1_window_ui.hpp"
#include "ps2/native_video.hpp"
#include <SDL.h>
#include <array>
#include <vector>
#include <algorithm>
#include <cstdint>
#include <functional>

namespace desktop_input {

// SDL/window-owner thread only. The game receives the snapshot through the
// existing atomic pad setters; it never calls SDL or polls global Windows keys.
class State {
public:
    // A physical event has one navigation lease, including a multi-detent
    // wheel event. A false result means the dispatcher neutralized its queue.
    enum class Change { press, release, tap };
    using EventSink=std::function<bool(int,Change,unsigned)>;
    using ResizeSink=std::function<void(int,int)>;
    void set_event_sink(EventSink sink,std::function<void()> cancel_pointer={}) {
        event_sink_=std::move(sink);cancel_pointer_=std::move(cancel_pointer);
    }
    void set_resize_sink(ResizeSink sink) {resize_sink_=std::move(sink);}
    void bind(SDL_Window *window) {
        window_ = window;
        id_ = window ? SDL_GetWindowID(window) : 0;
        set_focus(window && SDL_GetKeyboardFocus() == window);
    }
    bool focused() const { return focused_; }
    void publish_environment(bool widescreen, bool game_allowed) {
        int w = 0, h = 0, pw = 0, ph = 0;
        if (window_) {
            SDL_GetWindowSize(window_, &w, &h);
            SDL_GetWindowSizeInPixels(window_, &pw, &ph);
        }
        const std::array<int, 4> geometry{w, h, pw, ph};
        const bool drawable_changed=pw!=geometry_[2] || ph!=geometry_[3];
        if (viewport_revision_ && geometry == geometry_ && widescreen == viewport_wide_ && game_allowed == game_allowed_)
            return;
        ++viewport_revision_;
        geometry_ = geometry;
        viewport_wide_ = widescreen;
        game_allowed_ = game_allowed;
        // A monitor/DPI change may leave SDL's client size unchanged. Resize
        // the drawable before publishing the matching native canvas metrics.
        if(drawable_changed && pw>0 && ph>0 && resize_sink_)resize_sink_(pw,ph);
        publish_current_environment();
    }
    bool owns(const SDL_Event &e) const { return event_window(e) == id_; }
    void set_focus(bool focused) {
        if (focused_ == focused) return;
        focused_ = focused;
        keyboard_navigation().revoke_context();
        for (int input : active_inputs_) {
            if (slots_[input].held() && event_sink_) event_sink_(input, Change::release,1);
            slots_[input].reset();
        }
        active_inputs_.clear();
        pointer_bridge().clear();
        revoke_presentation();
    }
    void suppress() {
        keyboard_navigation().revoke_context();
        for (int input : active_inputs_) {
            auto &button = slots_[input];
            if (button.held() && event_sink_) event_sink_(input, Change::release,1);
            button.suppress();
        }
        pointer_bridge().clear();
        game_allowed_=false;
        revoke_presentation();
    }
    void handle(const SDL_Event &e, bool game_allowed, bool widescreen, std::uint64_t frame) {
        if (!owns(e)) return;
        publish_environment(widescreen, game_allowed);
        if (e.type == SDL_WINDOWEVENT) {
            if (e.window.event == SDL_WINDOWEVENT_FOCUS_LOST || e.window.event == SDL_WINDOWEVENT_MINIMIZED || e.window.event == SDL_WINDOWEVENT_CLOSE)
                set_focus(false);
            else if (e.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) set_focus(true);
            else if (e.window.event == SDL_WINDOWEVENT_LEAVE) pointer_bridge().cancel_hover();
            return;
        }
        if (e.type == SDL_KEYUP) { release(e.key.keysym.scancode); return; }
        if (e.type == SDL_MOUSEBUTTONUP) {
            if(e.button.button==SDL_BUTTON_LEFT) {
                int x=0,y=0;
                if(game_allowed && focused_ && mouse_event_position(e,window_,x,y))
                    pointer_bridge().drag_window(frame,x,y,source_viewport(widescreen),viewport_revision_,true);
                else pointer_bridge().cancel_drag();
            }
            release(mouse_input(e.button.button));return;
        }
        if (!focused_) return;
        if (e.type == SDL_KEYDOWN) {
            if (!e.key.repeat && (e.key.keysym.scancode==SDL_SCANCODE_ESCAPE || !keymap::is_reserved(e.key.keysym.scancode)))
                press(e.key.keysym.scancode, game_allowed);
        } else if (e.type == SDL_MOUSEBUTTONDOWN) {
            const int input = mouse_input(e.button.button);
            if (!input) return;
            if (!game_allowed) { press(input, false); return; }
            int x=0,y=0,nx=0,ny=0;
            if (!mouse_event_position(e,window_,x,y)) { press(input, false); return; }
            if (slots_[input].held()) return; // duplicate DOWN is not another click
            if (e.button.button == SDL_BUTTON_LEFT || e.button.button == SDL_BUTTON_RIGHT) {
                const auto result = pointer_bridge().click_window(frame,x,y,source_viewport(widescreen),viewport_revision_,e.button.button==SDL_BUTTON_RIGHT);
                if (::at1::pointer_trace::enabled())
                    std::fprintf(stderr,"[at1-pointer-click] frame=%llu x=%d y=%d button=%u focus=%u wide=%u revision=%llu displayed=%llu owned=%u generation=%llu pad=%u\n",
                        static_cast<unsigned long long>(frame),x,y,unsigned(e.button.button),unsigned(focused_),unsigned(widescreen),
                        static_cast<unsigned long long>(viewport_revision_),static_cast<unsigned long long>(pointer_bridge().displayed_source()),
                        unsigned(result.owned),static_cast<unsigned long long>(result.generation),unsigned(result.buttons));
                if (result.owned) {
                    press(input, false); // consume the matching UP too; no Square/Triangle leak
                    if (result.buttons & (1u << 13)) tap(kPointerConfirm, result.generation);
                    if (result.buttons & (1u << 14)) tap(kPointerCancel, result.generation);
                    return;
                }
            }
            // Mapped gameplay buttons retain their original fitted-scene gate.
            if(!viewport(x,y,widescreen,nx,ny)){press(input,false);return;}
            press(input, true);
        } else if (e.type == SDL_MOUSEMOTION) {
            int x=0,y=0;
            if (!game_allowed || !mouse_event_position(e,window_,x,y)) return;
            const auto viewport = source_viewport(widescreen);
            if (e.motion.state & SDL_BUTTON_LMASK) {
                pointer_bridge().drag_window(frame,x,y,viewport,viewport_revision_);
            } else {
                pointer_bridge().cancel_drag();
                if (e.motion.xrel || e.motion.yrel)
                    pointer_bridge().hover_window(frame,x,y,viewport,viewport_revision_);
            }
        } else if (e.type == SDL_MOUSEWHEEL && game_allowed && e.wheel.y) {
            int x = 0, y = 0;
            if (!mouse_event_position(e, window_, x, y)) return;
            const int direction=wheel_vertical(e.wheel);
            if(pointer_bridge().wheel_window(frame,x,y,source_viewport(widescreen),viewport_revision_,direction).owned)return;
            // Keep each detent as a distinct press/release in the ordered
            // action stream. Bound pathological synthetic events to the same
            // per-event budget as the pointer mailbox.
            const auto input = direction > 0 ? keymap::kWheelUp : keymap::kWheelDown;
            tap(input,0,unsigned(std::abs(std::clamp(direction,-16,16))));
        }
    }
    void validate_pointer_pulses(std::uint64_t frame) {
        for (int input : {kPointerConfirm, kPointerCancel}) {
            auto &button = slots_[input];
            if (button.pulse() && !pointer_bridge().dialogue_current(frame, button.generation(), input == kPointerCancel)) {
                button.reset();
                if (cancel_pointer_) cancel_pointer_();
            }
        }
    }
    Snapshot sample(std::uint64_t frame) {
        Snapshot out;
        if (!focused_) return out;
        validate_pointer_pulses(frame);
        std::erase_if(active_inputs_, [&](int input) {
            auto &button = slots_[input];
            if (button.sample(frame)) out.set(input);
            return !button.held() && !button.pulse();
        });
        return out;
    }
private:
    void track(int input) {
        if (std::find(active_inputs_.begin(), active_inputs_.end(), input) == active_inputs_.end())
            active_inputs_.push_back(input);
    }
    void publish_current_environment() {
        const auto [w,h,pw,ph]=geometry_;
        ::at1::window_ui::publish_display({w,h,pw,ph,viewport_revision_});
        pointer_bridge().publish_environment({true,focused_&&game_allowed_&&w>0&&h>0,
            viewport_wide_,viewport_revision_,w,h,pw,ph});
    }
    void revoke_presentation() {
        // Focus/menu loss and regain may both occur before the EE next reads
        // the host environment. Preserve that boundary in the same token as
        // geometry; clearing the click queue alone cannot retire a queued ACK.
        ++viewport_revision_;
        publish_current_environment();
    }
    void deliver(int input,Change change,unsigned count=1) {
        if(event_sink_ && !event_sink_(input,change,count)) {
            // The aggregate stick sample must observe the same reset as the
            // action stream. Held keys stay blocked until physical release.
            for(int active:active_inputs_)slots_[active].suppress();
        }
    }
    void press(int input, bool allowed) {
        if (input <= 0 || input >= kInputCount) return;
        const bool fresh=!slots_[input].held();
        if (fresh) track(input);
        slots_[input].press(allowed);
        if(fresh && allowed) deliver(input,Change::press);
    }
    void release(int input) {
        if (input <= 0 || input >= kInputCount) return;
        slots_[input].release();
        deliver(input,Change::release);
    }
    void tap(int input, std::uint64_t generation = 0,unsigned count=1) {
        track(input);
        slots_[input].tap(generation);
        deliver(input,Change::tap,count);
    }
    bool viewport(int x, int y, bool widescreen, int &nx, int &ny) const {
        return normalize_pointer(source_viewport(widescreen),x,y,nx,ny);
    }
    ClientViewport source_viewport(bool widescreen) const {
        const auto [w,h,pw,ph] = geometry_;
        const auto aspect = at1::camera::drawable_aspect(pw,ph,widescreen);
        const auto r = ps2::native_video::client_viewport(ps2::native_video::fit(pw,ph,aspect),pw,ph,w,h);
        return {r.x,r.y,r.width,r.height};
    }
    EventSink event_sink_;
    ResizeSink resize_sink_;
    std::function<void()> cancel_pointer_;
    SDL_Window *window_{};
    Uint32 id_{};
    bool focused_{},game_allowed_{};
    std::array<int, 4> geometry_{};
    std::uint64_t viewport_revision_{};
    bool viewport_wide_{};
    std::array<ButtonState, kInputCount> slots_{};
    std::vector<int> active_inputs_;
};


} // namespace desktop_input




