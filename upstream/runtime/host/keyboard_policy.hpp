#pragma once
#include <SDL.h>

// Only a fresh press in the focused game window can invoke a host hotkey.
namespace keyboard_policy {
inline bool host_keydown(const SDL_Event &e,Uint32 window,bool focused) {
    return focused && e.type==SDL_KEYDOWN && e.key.windowID==window && !e.key.repeat;
}
}
