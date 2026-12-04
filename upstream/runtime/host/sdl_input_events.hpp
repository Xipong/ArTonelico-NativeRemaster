#pragma once
#include "keymap.hpp"
#include <SDL.h>
#include <limits>
#include <algorithm>

// SDL backend decoding only. No input lifetime, routing or game state.
namespace desktop_input {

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
    // Preserve all detents, including coalesced SDL events. Saturate only
    // INT_MIN to keep the flipped direction representable.
    const int steps=std::max(int(e.y),-std::numeric_limits<int>::max());
    return e.direction==SDL_MOUSEWHEEL_FLIPPED ? -steps : steps;
}

} // namespace desktop_input
