// Exercise the actual SDL cursor owner without external artwork files.
#include "at1_cursor.hpp"

#include <cassert>

int main() {
    if (SDL_Init(SDL_INIT_VIDEO) != 0) return 1;
    auto *window = SDL_CreateWindow("cursor", 0, 0, 320, 240, SDL_WINDOW_HIDDEN);
    assert(window);
    {
        at1_host_input::Cursor cursor;
        assert(cursor.initialize());
        cursor.update_owned(true, true, 32);
        assert(SDL_ShowCursor(SDL_QUERY) == SDL_DISABLE);
        SDL_Event motion{};
        motion.type = SDL_MOUSEMOTION;
        motion.motion.windowID = SDL_GetWindowID(window);
        motion.motion.xrel = 1;
        cursor.event(motion, motion.motion.windowID, true);
        std::array<SDL_Cursor *, 3> selected{};
        unsigned index = 0;
        for (const int size : {32, 48, 64}) {
            cursor.update_owned(true, true, size);
            auto *current = SDL_GetCursor();
            assert(current && current != SDL_GetDefaultCursor());
            assert(SDL_ShowCursor(SDL_QUERY) == SDL_ENABLE);
            selected[index++] = current;
        }
        assert(selected[0] != selected[1] && selected[1] != selected[2] && selected[0] != selected[2]);
        cursor.update_owned(false, true, 48);
        assert(SDL_GetCursor() == SDL_GetDefaultCursor() && SDL_ShowCursor(SDL_QUERY) == SDL_ENABLE);
        cursor.update_owned(true, false, 48);
        assert(SDL_GetCursor() == SDL_GetDefaultCursor());
        cursor.update_owned(true, true, 48);
        assert(SDL_GetCursor() == selected[1]);
        SDL_Event stick{};
        stick.type=SDL_CONTROLLERAXISMOTION;
        stick.caxis.axis=SDL_CONTROLLER_AXIS_LEFTX;
        const auto move=[&](SDL_JoystickID pad) {
            stick.caxis.which=pad;
            stick.caxis.value=24000;
            cursor.event(stick,motion.motion.windowID,true,pad);
            cursor.update_owned(true,true,48);
            return SDL_ShowCursor(SDL_QUERY);
        };
        assert(move(4)==SDL_DISABLE);
        cursor.event(motion,motion.motion.windowID,true);
        assert(move(4)==SDL_ENABLE); // held stick jitter is not new activity
        SDL_Event lost{};
        lost.type=SDL_WINDOWEVENT;lost.window.windowID=motion.motion.windowID;
        lost.window.event=SDL_WINDOWEVENT_FOCUS_LOST;
        cursor.event(lost,motion.motion.windowID,false);
        cursor.event(motion,motion.motion.windowID,true);
        assert(move(4)==SDL_DISABLE); // released out of focus, then pressed again
        cursor.event(motion,motion.motion.windowID,true);
        assert(move(7)==SDL_DISABLE); // a new pad does not inherit the old stick
        cursor.event(motion,motion.motion.windowID,true);
        // An unavailable handle has the same selection behavior as a backend
        // refusing color-cursor creation: visible, usable system pointer.
        cursor.release();
        for (const int size : {32, 48, 64}) {
            assert(!cursor.ready(size));
            cursor.update_owned(true, true, size);
            assert(SDL_GetCursor() == SDL_GetDefaultCursor() && SDL_ShowCursor(SDL_QUERY) == SDL_ENABLE);
        }
        assert(cursor.initialize());
        cursor.update_owned(true, true, 48);
        assert(SDL_GetCursor() != SDL_GetDefaultCursor());
        assert(SDL_GetWindowGrab(window) == SDL_FALSE);
        assert(SDL_GetRelativeMouseMode() == SDL_FALSE);
    }
    SDL_DestroyWindow(window);
    SDL_Quit();
}
