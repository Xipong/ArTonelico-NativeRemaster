// Exercise the actual SDL cursor owner without external artwork files.
#include "at1_cursor.hpp"

#include <cassert>
#include <limits>
#include <type_traits>

using at1_host_input::Cursor;

static_assert(!std::is_copy_constructible_v<Cursor>);
static_assert(!std::is_copy_assignable_v<Cursor>);

static SDL_Cursor *prepare_host_cursor(Uint32 window_id) {
    if (auto *system = SDL_GetDefaultCursor()) return system;
    if (auto *current = SDL_GetCursor()) return current;

    // Some SDL dummy drivers have no system cursor. First exercise a host
    // with no restorable handle at all, including a real mouse movement.
    {
        Cursor empty;
        assert(!empty.initialize());
        SDL_Event move{};
        move.type = SDL_MOUSEMOTION;
        move.motion.windowID = window_id;
        move.motion.xrel = 1;
        empty.event(move, window_id, true);
        empty.update_owned(true, true, 48);
        assert(!empty.ready(48) && SDL_GetCursor() == nullptr);
        assert(SDL_ShowCursor(SDL_QUERY) == SDL_ENABLE);
    }

    // Give that host a real SDL cursor distinct from all three game assets.
    // It must survive the game cursor owner. SDL frees it at video shutdown.
    auto *surface = SDL_CreateRGBSurfaceWithFormat(0, 8, 8, 32, SDL_PIXELFORMAT_RGBA32);
    assert(surface);
    auto *host = SDL_CreateColorCursor(surface, 0, 0);
    SDL_FreeSurface(surface);
    assert(host);
    SDL_SetCursor(host);
    assert(SDL_GetCursor() == host);
    return host;
}

static void check_scale() {
    int scale = -1;
    assert(Cursor::parse_scale(nullptr, scale) && scale == 0);
    assert(Cursor::parse_scale("auto", scale) && scale == 0);
    assert(Cursor::parse_scale("100", scale) && scale == 100);
    assert(Cursor::parse_scale("150", scale) && scale == 150);
    assert(Cursor::parse_scale("200", scale) && scale == 200);
    for (auto *invalid : {"", "AUTO", "0150", "125", "150 "})
        assert(!Cursor::parse_scale(invalid, scale) && scale == 0);
    assert(Cursor::selected_size(96, 900) == 48);
    assert(Cursor::selected_size(96, 901) == 32);
    assert(Cursor::selected_size(96, 0) == 32);
    assert(Cursor::selected_size(120, 900, 100) == 48);
    assert(Cursor::dpi_size(119) == 32 && Cursor::dpi_size(120) == 48);
    assert(Cursor::dpi_size(167) == 48 && Cursor::dpi_size(168) == 64);
    assert(Cursor::dpi_size(std::numeric_limits<float>::quiet_NaN()) == 32);
    assert(Cursor::hotspot(32) == 2 && Cursor::hotspot(48) == 3 && Cursor::hotspot(64) == 4);
}

int main() {
    if (SDL_Init(SDL_INIT_VIDEO) != 0) return 1;
    auto *window = SDL_CreateWindow("cursor", 0, 0, 320, 240, SDL_WINDOW_HIDDEN);
    assert(window);
    check_scale();
    auto *fallback = prepare_host_cursor(SDL_GetWindowID(window));
    {
        Cursor cursor;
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
            assert(current && current != fallback);
            assert(SDL_ShowCursor(SDL_QUERY) == SDL_ENABLE);
            selected[index++] = current;
        }
        assert(selected[0] != selected[1] && selected[1] != selected[2] && selected[0] != selected[2]);
        cursor.update_owned(true, true, 48, true);
        assert(SDL_ShowCursor(SDL_QUERY) == SDL_DISABLE);
        cursor.update_owned(true, true, 40);
        assert(!cursor.ready(40) && SDL_GetCursor() == fallback);
        cursor.update_owned(true, true, 64);
        assert(SDL_GetCursor() == selected[2]);
        cursor.update_owned(false, true, 48);
        assert(SDL_GetCursor() == fallback && SDL_ShowCursor(SDL_QUERY) == SDL_ENABLE);
        cursor.update_owned(true, true, 32);
        assert(SDL_GetCursor() == selected[0]);
        cursor.update_owned(true, false, 48);
        assert(SDL_GetCursor() == fallback);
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
        assert(SDL_GetCursor() == fallback);
        cursor.release();
        for (const int size : {32, 48, 64}) {
            assert(!cursor.ready(size));
            cursor.update_owned(true, true, size);
            assert(SDL_GetCursor() == fallback && SDL_ShowCursor(SDL_QUERY) == SDL_ENABLE);
        }
        assert(cursor.initialize());
        cursor.update_owned(true, true, 48);
        assert(SDL_GetCursor() != fallback);
        assert(SDL_GetWindowGrab(window) == SDL_FALSE);
        assert(SDL_GetRelativeMouseMode() == SDL_FALSE);
    }
    assert(SDL_GetCursor() == fallback && SDL_ShowCursor(SDL_QUERY) == SDL_ENABLE);
    SDL_DestroyWindow(window);
    SDL_Quit();
}
