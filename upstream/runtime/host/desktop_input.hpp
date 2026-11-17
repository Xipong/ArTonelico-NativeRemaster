#pragma once

#include "keymap.hpp"
#include "desktop_pointer.hpp"
#include "ps2/native_video.hpp"
#include <SDL.h>
#include <array>
#include <bitset>
#include <cstdint>

namespace desktop_input {
constexpr int kPointerConfirm = 1020, kPointerCancel = 1021, kInputCount = 1024;
using Snapshot = std::bitset<kInputCount>;

inline int mouse_input(Uint8 button) {
    switch (button) {
    case SDL_BUTTON_LEFT: return keymap::kMouseLeft;
    case SDL_BUTTON_MIDDLE: return keymap::kMouseMiddle;
    case SDL_BUTTON_RIGHT: return keymap::kMouseRight;
    case SDL_BUTTON_X1: return keymap::kMouseX1;
    case SDL_BUTTON_X2: return keymap::kMouseX2;
    default: return 0;
    }
}
inline Uint32 event_window(const SDL_Event &e) {
    switch (e.type) {
    case SDL_KEYDOWN: case SDL_KEYUP: return e.key.windowID;
    case SDL_MOUSEBUTTONDOWN: case SDL_MOUSEBUTTONUP: return e.button.windowID;
    case SDL_MOUSEMOTION: return e.motion.windowID;
    case SDL_MOUSEWHEEL: return e.wheel.windowID;
    case SDL_WINDOWEVENT: return e.window.windowID;
    default: return 0;
    }
}
inline bool desktop_event(const SDL_Event &e) {
    return e.type == SDL_KEYDOWN || e.type == SDL_KEYUP || e.type == SDL_MOUSEBUTTONDOWN ||
           e.type == SDL_MOUSEBUTTONUP || e.type == SDL_MOUSEMOTION || e.type == SDL_MOUSEWHEEL;
}

// Use the position attached to THIS event, never the later polled cursor.
// SDL's renderer event filter may already have converted window coordinates to
// logical rendering coordinates. Undo only that transformation before hit tests
// against the fitted viewport / drawable-pixel menus.
inline bool mouse_event_position(const SDL_Event &e, SDL_Window *window, int &x, int &y) {
    if (!window || event_window(e) != SDL_GetWindowID(window)) return false;
    if (e.type == SDL_MOUSEMOTION) { x=e.motion.x; y=e.motion.y; }
    else if (e.type == SDL_MOUSEBUTTONDOWN || e.type == SDL_MOUSEBUTTONUP) { x=e.button.x; y=e.button.y; }
#if SDL_VERSION_ATLEAST(2, 26, 0)
    else if (e.type == SDL_MOUSEWHEEL) { x=e.wheel.mouseX; y=e.wheel.mouseY; }
#endif
    else return false;
    if (auto *renderer=SDL_GetRenderer(window)) {
        int w=0,h=0;SDL_RenderGetLogicalSize(renderer,&w,&h);
        if (w>0 && h>0) {
#if SDL_VERSION_ATLEAST(2, 0, 18)
            SDL_RenderLogicalToWindow(renderer,float(x),float(y),&x,&y);
#else
            return false; // no guessed/polled coordinate fallback on old SDL
#endif
        }
    }
    return true;
}
inline int wheel_vertical(const SDL_MouseWheelEvent &e) {
    // Saturated direction, not negation: even an INT_MIN synthetic value is safe.
    const int direction=(e.y>0)-(e.y<0);
    return e.direction==SDL_MOUSEWHEEL_FLIPPED ? -direction : direction;
}

// SDL/window-owner thread only. The game receives the snapshot through the
// existing atomic pad setters; it never calls SDL or polls global Windows keys.
class State {
public:
    void bind(SDL_Window *window) {
        window_ = window;
        id_ = window ? SDL_GetWindowID(window) : 0;
        set_focus(window && SDL_GetKeyboardFocus() == window);
    }
    bool focused() const { return focused_; }
    void publish_environment(bool external, bool widescreen, bool game_allowed) {
        int w = 0, h = 0, pw = 0, ph = 0;
        if (window_) {
            SDL_GetWindowSize(window_, &w, &h);
            SDL_GetWindowSizeInPixels(window_, &pw, &ph);
        }
        const std::array<int, 4> geometry{w, h, pw, ph};
        if (!viewport_revision_ || geometry != geometry_ || widescreen != viewport_wide_) {
            ++viewport_revision_; geometry_ = geometry; viewport_wide_ = widescreen;
        }
        pointer_bridge().publish_environment({true, focused_ && game_allowed && w > 0 && h > 0,
                                             external, widescreen, viewport_revision_});
    }
    bool owns(const SDL_Event &e) const { return event_window(e) == id_; }
    void set_focus(bool focused) {
        if (focused_ == focused) return;
        focused_ = focused;
        keyboard_navigation().revoke();
        slots_ = {};
        pointer_bridge().clear();
        if (!focused_) {
            auto environment = pointer_bridge().environment();
            environment.focused = false;
            pointer_bridge().publish_environment(environment);
        }
    }
    void suppress() {
        keyboard_navigation().revoke();
        for (auto &s : slots_) { s.blocked = s.held; s.pulse = s.presented = false; }
        pointer_bridge().clear();
    }
    void handle(const SDL_Event &e, bool game_allowed, bool widescreen, std::uint64_t frame) {
        if (!owns(e)) return;
        publish_environment(pointer_bridge().environment().external, widescreen, game_allowed);
        if (e.type == SDL_WINDOWEVENT) {
            if (e.window.event == SDL_WINDOWEVENT_FOCUS_LOST || e.window.event == SDL_WINDOWEVENT_MINIMIZED || e.window.event == SDL_WINDOWEVENT_CLOSE)
                set_focus(false);
            else if (e.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) set_focus(true);
            return;
        }
        if (e.type == SDL_KEYUP) { release(e.key.keysym.scancode); return; }
        if (e.type == SDL_MOUSEBUTTONUP) {
            if(e.button.button==SDL_BUTTON_LEFT) {
                int x=0,y=0,nx=0,ny=0;
                if(game_allowed && focused_ && mouse_event_position(e,window_,x,y) && viewport(x,y,widescreen,nx,ny))
                    pointer_bridge().drag(frame,nx,ny,true);
                else pointer_bridge().cancel_drag();
            }
            release(mouse_input(e.button.button));return;
        }
        if (!focused_) return;
        if (e.type == SDL_KEYDOWN) {
            if (!e.key.repeat && !keymap::is_reserved(e.key.keysym.scancode)) press(e.key.keysym.scancode, game_allowed);
        } else if (e.type == SDL_MOUSEBUTTONDOWN) {
            const int input = mouse_input(e.button.button);
            if (!input) return;
            if (!game_allowed) { press(input, false); return; }
            int x=0,y=0,nx=0,ny=0;
            if (!mouse_event_position(e,window_,x,y) || !viewport(x,y,widescreen,nx,ny)) { press(input, false); return; }
            if (slots_[input].held) return; // duplicate DOWN is not another click
            if (e.button.button == SDL_BUTTON_LEFT || e.button.button == SDL_BUTTON_RIGHT) {
                const auto result = pointer_bridge().click(frame, nx, ny, e.button.button == SDL_BUTTON_RIGHT);
                if (result.owned) {
                    press(input, false); // consume the matching UP too; no Square/Triangle leak
                    if (result.buttons & (1u << 13)) tap(kPointerConfirm, result.generation);
                    if (result.buttons & (1u << 14)) tap(kPointerCancel, result.generation);
                    return;
                }
            }
            press(input, true);
        } else if (e.type == SDL_MOUSEMOTION) {
            int x=0,y=0,nx=0,ny=0;
            if(game_allowed && (e.motion.state & SDL_BUTTON_LMASK) && mouse_event_position(e,window_,x,y) && viewport(x,y,widescreen,nx,ny))
                pointer_bridge().drag(frame,nx,ny);
            else pointer_bridge().cancel_drag();
        } else if (e.type == SDL_MOUSEWHEEL && game_allowed && e.wheel.y) {
            int x = 0, y = 0, nx = 0, ny = 0;
#if SDL_VERSION_ATLEAST(2, 26, 0)
            if (!mouse_event_position(e,window_,x,y)) return;
#else
            SDL_GetMouseState(&x, &y); // local coordinates only, never global key/button state
#endif
            if (!viewport(x, y, widescreen, nx, ny)) return;
            const int direction=wheel_vertical(e.wheel);
            if(pointer_bridge().wheel(frame,nx,ny,direction).owned)return;
            const bool up = direction > 0;
            tap(up ? keymap::kWheelUp : keymap::kWheelDown);
        }
    }
    Snapshot sample(std::uint64_t frame) {
        Snapshot out;
        if (!focused_) return out;
        for (int i = 1; i < kInputCount; ++i) {
            auto &s = slots_[i];
            if (s.pulse && (i == kPointerConfirm || i == kPointerCancel) &&
                !pointer_bridge().dialogue_current(frame, s.generation, i == kPointerCancel)) { s = {}; continue; }
            // Window polling is faster than EE frames. Do NOT erase a DOWN/UP
            // pair, nor overwrite its published press before a frame advances.
            if (s.pulse && !s.presented) { s.presented = true; s.frame = frame; }
            else if (s.pulse && s.frame != frame) s.pulse = s.presented = false;
            if (!s.blocked && (s.held || s.pulse)) out.set(i);
        }
        return out;
    }
private:
    struct Slot { bool held{}, pulse{}, presented{}, blocked{}; std::uint64_t frame{}, generation{}; };
    void press(int input, bool allowed) {
        if (input <= 0 || input >= kInputCount) return;
        auto &s = slots_[input];
        if (s.held) return;
        s.held = true;
        s.blocked = !allowed;
        if (allowed) { s.pulse = true; s.presented = false; }
    }
    void release(int input) {
        if (input <= 0 || input >= kInputCount) return;
        slots_[input].held = slots_[input].blocked = false;
    }
    void tap(int input, std::uint64_t generation = 0) {
        slots_[input].pulse = true; slots_[input].presented = false; slots_[input].generation = generation;
    }
    bool viewport(int x, int y, bool widescreen, int &nx, int &ny) const {
        int width = 0, height = 0;
        SDL_GetWindowSize(window_, &width, &height);
        const auto r = ps2::native_video::fit(width, height, widescreen);
        if (!r.width || !r.height || x < r.x || y < r.y || x >= r.x + r.width || y >= r.y + r.height) return false;
        nx = static_cast<int>(static_cast<std::int64_t>(x - r.x) * 65536 / r.width);
        ny = static_cast<int>(static_cast<std::int64_t>(y - r.y) * 65536 / r.height);
        return true;
    }
    SDL_Window *window_{};
    Uint32 id_{};
    bool focused_{};
    std::array<int, 4> geometry_{};
    std::uint64_t viewport_revision_{};
    bool viewport_wide_{};
    std::array<Slot, kInputCount> slots_{};
};

inline bool action_down(const keymap::Config &config, const Snapshot &state, int action) {
    for (int input : config.inputs[action])
        if (input > 0 && input < kInputCount && state.test(input)) return true;
    return false;
}
inline std::uint16_t buttons(const keymap::Config &config, const Snapshot &state) {
    constexpr std::uint16_t masks[] = {1u<<4, 1u<<6, 1u<<7, 1u<<5,
        0,0,0,0,0,0,0,0, 1u<<14, 1u<<13, 1u<<15, 1u<<12,
        1u<<10, 1u<<11, 1u<<8, 1u<<9, 1u<<1, 1u<<2, 1u<<3, 1u<<0};
    std::uint16_t result = 0;
    for (int i = 0; i <= keymap::Select; ++i)
        if (action_down(config, state, i)) result |= masks[i];
    if (action_down(config, state, keymap::Rage)) result |= (1u<<1) | (1u<<2);
    if (state.test(kPointerConfirm)) result |= 1u<<13;
    if (state.test(kPointerCancel)) result |= 1u<<14;
    return result;
}
} // namespace desktop_input




