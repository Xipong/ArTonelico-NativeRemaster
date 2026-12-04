#pragma once
#include "keymap.hpp"
#include <SDL.h>
#include <limits>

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
// The Vulkan window receives SDL client coordinates directly.
inline bool mouse_event_position(const SDL_Event &e, SDL_Window *window, int &x, int &y) {
    if (!window || event_window(e) != SDL_GetWindowID(window)) return false;
    if (e.type == SDL_MOUSEMOTION) { x=e.motion.x; y=e.motion.y; }
    else if (e.type == SDL_MOUSEBUTTONDOWN || e.type == SDL_MOUSEBUTTONUP) { x=e.button.x; y=e.button.y; }
    else if (e.type == SDL_MOUSEWHEEL) { x=e.wheel.mouseX; y=e.wheel.mouseY; }
    else return false;
    return true;
}
inline int wheel_vertical(const SDL_MouseWheelEvent &e) {
    // Preserve the detent count. A synthetic INT_MIN flipped event must not
    // overflow; normal SDL wheel values fit without saturation.
    if (e.direction != SDL_MOUSEWHEEL_FLIPPED) return e.y;
    return e.y == std::numeric_limits<int>::min() ? std::numeric_limits<int>::max() : -e.y;
}

} // namespace desktop_input
