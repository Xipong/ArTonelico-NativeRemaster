#pragma once

#include "keymap.hpp"
#include "at1_pointer_trace.hpp"
#include <cstdio>
#include "sdl_input_events.hpp"
#include "desktop_pointer.hpp"
#include "native_input_coordinates.hpp"
#include "window/desktop_buttons.hpp"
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
#include <cmath>

namespace desktop_input {

// SDL/window-owner thread only. The game receives the snapshot through the
// existing atomic pad setters; it never calls SDL or polls global Windows keys.
class State : public WindowButtons<kInputCount> {
public:
    // A physical event has one navigation lease, including a multi-detent
    // wheel event. A false result means the dispatcher neutralized its queue.
    using ResizeSink=std::function<void(int,int)>;
    void set_event_sink(EventSink sink,std::function<void()> cancel_pointer={}) {
        event_sink_=std::move(sink);cancel_pointer_=std::move(cancel_pointer);
    }
    void set_resize_sink(ResizeSink sink) {resize_sink_=std::move(sink);}
    void bind(SDL_Window *window) {
        set_focus(bind_window(window));
    }
    void publish_environment(bool widescreen, bool game_allowed) {
        const auto before = viewport_.geometry;
        if (!update_viewport(widescreen, game_allowed, [](int pw, int ph, bool wide) {
                return ps2::native_video::fit(pw, ph, at1::camera::drawable_aspect(pw, ph, wide));
            })) return;
        const auto pw = viewport_.geometry.pixels_w, ph = viewport_.geometry.pixels_h;
        const bool drawable_changed = pw != before.pixels_w || ph != before.pixels_h;
        // A monitor/DPI change may leave SDL's client size unchanged. Resize
        // the drawable before publishing the matching native canvas metrics.
        if(drawable_changed && pw>0 && ph>0 && resize_sink_)resize_sink_(pw,ph);
        publish_current_environment();
    }
    bool owns(const SDL_Event &e) const { return id_ && event_window(e) == id_; }
    void set_focus(bool focused) {
        if (focus_changed(focused)) retire_inputs(true);
    }
    void suppress() {
        viewport_.allowed = false;
        retire_inputs(false);
    }
    void handle(const SDL_Event &e, bool game_allowed, bool widescreen, std::uint64_t frame) {
        if (!owns(e)) return;
        // The poll boundary and window events refresh size and DPI. Reuse
        // their exact fitted rectangle across high-rate motion samples.
        if (e.type != SDL_MOUSEMOTION || !viewport_.revision || widescreen != viewport_.wide || game_allowed != viewport_.allowed)
            publish_environment(widescreen, game_allowed);
        route_buttons(e, game_allowed, [this](bool gained) { set_focus(gained); },
                      [&] { return route_pointer(e, game_allowed, frame); });
    }
private:
    bool route_pointer(const SDL_Event &e, bool game_allowed, std::uint64_t frame) {
        const auto &scene = viewport_.scene;
        if (e.type == SDL_WINDOWEVENT) {
            pointer_bridge().cancel_hover(); // SDL_WINDOWEVENT_LEAVE
        } else if (e.type == SDL_MOUSEBUTTONUP) {
            if(e.button.button==SDL_BUTTON_LEFT) {
                if(game_allowed && focused_ && mouse_held(e.button.button))
                    pointer_bridge().drag_window(frame,e.button.x,e.button.y,scene,viewport_.revision,true);
                else pointer_bridge().cancel_drag();
            }
        } else if (e.type == SDL_MOUSEBUTTONDOWN) {
            const int x=e.button.x,y=e.button.y;
            if (e.button.button == SDL_BUTTON_LEFT || e.button.button == SDL_BUTTON_RIGHT) {
                const auto result = pointer_bridge().click_window(frame,x,y,scene,viewport_.revision,e.button.button==SDL_BUTTON_RIGHT);
                if (::at1::pointer_trace::enabled())
                    std::fprintf(stderr,"[at1-pointer-click] frame=%llu x=%d y=%d button=%u focus=%u wide=%u revision=%llu displayed=%llu owned=%u generation=%llu pad=%u\n",
                        static_cast<unsigned long long>(frame),x,y,unsigned(e.button.button),unsigned(focused_),unsigned(viewport_.wide),
                        static_cast<unsigned long long>(viewport_.revision),static_cast<unsigned long long>(pointer_bridge().displayed_source()),
                        unsigned(result.owned),static_cast<unsigned long long>(result.generation),unsigned(result.buttons));
                if (result.owned) {
                    press(mouse_input(e.button.button), false); // consume the matching UP too
                    if (result.buttons & (1u << 13)) tap(kPointerConfirm, result.generation);
                    if (result.buttons & (1u << 14)) tap(kPointerCancel, result.generation);
                    return true;
                }
            }
        } else if (e.type == SDL_MOUSEMOTION) {
            const auto &m = e.motion;
            if (m.state & SDL_BUTTON_LMASK)
                pointer_bridge().drag_window(frame,m.x,m.y,scene,viewport_.revision);
            else if (m.xrel || m.yrel)
                pointer_bridge().hover_window(frame,m.x,m.y,scene,viewport_.revision);
            else pointer_bridge().cancel_drag();
        } else if (e.type == SDL_MOUSEWHEEL) {
            int direction = 0;
            const auto resolve = [&](std::uint64_t owner) {
                direction = wheel_.steps(e.wheel, owner);
                return direction;
            };
            if (!pointer_bridge().wheel_window(frame,e.wheel.mouseX,e.wheel.mouseY,scene,viewport_.revision,resolve).owned)
                wheel_taps(direction);
            return true; // resolved under the pointer owner's lock, never count twice
        }
        return false;
    }
public:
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
        if (focused_) validate_pointer_pulses(frame);
        return sample_buttons(frame);
    }
private:
    void retire_inputs(bool forget_held) {
        keyboard_navigation().revoke_context();
        retire_buttons(forget_held);
        pointer_bridge().clear();
        revoke_presentation();
    }
    void publish_current_environment() {
        const auto [w,h,pw,ph]=viewport_.geometry;
        ::at1::window_ui::publish_display({w,h,pw,ph,viewport_.revision});
        pointer_bridge().publish_environment({true,focused_&&viewport_.allowed&&w>0&&h>0,
            viewport_.wide,viewport_.revision,w,h,pw,ph});
    }
    void revoke_presentation() {
        // Focus/menu loss and regain may both occur before the EE next reads
        // the host environment. Preserve that boundary in the same token as
        // geometry; clearing the click queue alone cannot retire a queued ACK.
        ++viewport_.revision;
        publish_current_environment();
    }
    ResizeSink resize_sink_;
    std::function<void()> cancel_pointer_;
};

} // namespace desktop_input
