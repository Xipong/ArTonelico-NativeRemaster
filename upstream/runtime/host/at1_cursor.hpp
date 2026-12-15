#pragma once

#include "at1_cursor_art.hpp"
#include "controller_motion.hpp"
#include <SDL.h>
#include <SDL_syswm.h>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <string_view>

namespace at1_host_input {

// The window owns the artwork handles. SDL owns the system cursor.
class Cursor {
public:
    Cursor() = default;
    Cursor(const Cursor &) = delete;
    Cursor &operator=(const Cursor &) = delete;
    ~Cursor() { release(); }

    static bool parse_scale(const char *text, int &scale) {
        scale = 0;
        const std::string_view value = text ? text : "auto";
        if (value == "auto") return true;
        if (value == "100") scale = 100;
        else if (value == "150") scale = 150;
        else if (value == "200") scale = 200;
        else return false;
        return true;
    }

    static int selected_size(float dpi, int logical_height, int scale = 0) {
        if (!std::isfinite(dpi) || dpi <= 0) dpi = 96;
        const bool small = logical_height > 0 && logical_height <= 900;
        const double base = scale ? 32.0 * scale / 100.0 : (small ? 48.0 : 32.0);
        const double requested = base * dpi / 96.0;
        // Choose the closest original asset. Ties use the larger cursor.
        return requested < 40 ? 32 : (requested < 56 ? 48 : 64);
    }
    static int dpi_size(float dpi) { return selected_size(dpi, 1080); }
    static int hotspot(int size) { return (3 * size + 24) / 48; }
    void set_scale(int scale) { scale_ = scale; }

    static float effective_dpi(SDL_Window *window) {
#ifdef _WIN32
        SDL_SysWMinfo info{};
        SDL_VERSION(&info.version);
        if (SDL_GetWindowWMInfo(window, &info) && info.subsystem == SDL_SYSWM_WINDOWS) {
            using GetDpi = UINT(WINAPI *)(HWND);
            const auto get_dpi = reinterpret_cast<GetDpi>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
            if (get_dpi) {
                if (const auto dpi = get_dpi(info.info.win.window)) return float(dpi);
            }
        }
#endif
        float dpi = 96;
        const int display = SDL_GetWindowDisplayIndex(window);
        if (display < 0 || SDL_GetDisplayDPI(display, &dpi, nullptr, nullptr) != 0 ||
            !std::isfinite(dpi) || dpi <= 0) return 96;
        return dpi;
    }

    static int window_size(SDL_Window *window, int scale = 0) {
        int height = 0;
        SDL_GetWindowSize(window, nullptr, &height);
        const float dpi = effective_dpi(window);
#ifdef _WIN32
        // Win32 reports per-monitor-aware client coordinates in pixels.
        height = int(std::lround(height * 96.0 / dpi));
#endif
        return selected_size(dpi, height, scale);
    }

    // Mouse activity controls visibility even when no widget accepts the input.
    void event(const SDL_Event &e, Uint32 window_id, bool focused, SDL_JoystickID port0 = -1) {
        if (e.type == SDL_WINDOWEVENT && e.window.windowID == window_id &&
            (e.window.event == SDL_WINDOWEVENT_FOCUS_LOST || e.window.event == SDL_WINDOWEVENT_LEAVE ||
             e.window.event == SDL_WINDOWEVENT_MINIMIZED))
            mouse_active_ = false;
        if (!focused) {
            motion_.reset();
            return;
        }
        if (mouse_input(e, window_id)) mouse_active_ = true;
        if (port0 < 0) return;
        if ((e.type == SDL_CONTROLLERBUTTONDOWN && e.cbutton.which == port0) || motion_.activated(e, port0))
            mouse_active_ = false;
    }

    bool initialize() {
        release();
        // SDL_SetCursor(nullptr) redraws the current cursor. Without a system
        // default, borrow the host's existing cursor until release. If neither
        // exists, selecting artwork would leave no way to deselect it safely.
        fallback_ = SDL_GetDefaultCursor();
        if (!fallback_) fallback_ = SDL_GetCursor();
        if (!fallback_) return false;
        cursors_[0] = create<32>(cursor_art::rgba32);
        cursors_[1] = create<48>(cursor_art::rgba48);
        cursors_[2] = create<64>(cursor_art::rgba64);
        return std::all_of(cursors_.begin(), cursors_.end(), [](auto *cursor) { return cursor != nullptr; });
    }

    bool ready(int size) const { return artwork(size) != nullptr; }

    void update_owned(bool inside, bool focused, int size, bool relative = false) {
        apply(display(inside, focused, relative), size);
    }

    void update(SDL_Window *window) {
        const auto mode = display(SDL_GetMouseFocus() == window, SDL_GetKeyboardFocus() == window,
                                  SDL_GetRelativeMouseMode() == SDL_TRUE);
        // Only visible game artwork depends on the client dimensions and DPI.
        apply(mode, mode == Display::artwork ? window_size(window, scale_) : 0);
    }

    void release() {
        if (SDL_WasInit(SDL_INIT_VIDEO)) {
            auto *current = SDL_GetCursor();
            if (current && std::find(cursors_.begin(), cursors_.end(), current) != cursors_.end())
                SDL_SetCursor(fallback_);
            for (auto *cursor : cursors_) SDL_FreeCursor(cursor);
            SDL_ShowCursor(SDL_ENABLE);
        }
        cursors_ = {};
        fallback_ = nullptr;
    }

private:
    enum class Display { hidden, fallback, artwork };

    Display display(bool inside, bool focused, bool relative) const {
        if (!inside || !focused) return Display::fallback;
        if (!mouse_active_ || relative) return Display::hidden;
        return fallback_ ? Display::artwork : Display::fallback;
    }

    void apply(Display mode, int size) {
        const bool show = mode != Display::hidden;
        if (show) {
            auto *desired = mode == Display::artwork ? artwork(size) : nullptr;
            if (!desired) desired = fallback_;
            if (desired && SDL_GetCursor() != desired) SDL_SetCursor(desired);
        }
        if (SDL_ShowCursor(SDL_QUERY) != int(show)) SDL_ShowCursor(show ? SDL_ENABLE : SDL_DISABLE);
    }

    static bool mouse_input(const SDL_Event &e, Uint32 window_id) {
        switch (e.type) {
        case SDL_MOUSEMOTION:
            return e.motion.windowID == window_id && (e.motion.xrel || e.motion.yrel);
        case SDL_MOUSEBUTTONDOWN:
        case SDL_MOUSEBUTTONUP:
            return e.button.windowID == window_id;
        case SDL_MOUSEWHEEL:
            return e.wheel.windowID == window_id &&
                   (e.wheel.x || e.wheel.y || e.wheel.preciseX || e.wheel.preciseY);
        default:
            return false;
        }
    }

    SDL_Cursor *artwork(int size) const {
        const auto it = std::find(sizes.begin(), sizes.end(), size);
        return it == sizes.end() ? nullptr : cursors_[it - sizes.begin()];
    }

    template<int Size, std::size_t N>
    static SDL_Cursor *create(const unsigned char (&art)[N]) {
        static_assert(N == Size * Size * 4);
        // SDL's temporary surface borrows a writable copy of the artwork.
        std::array<Uint8, N> pixels;
        std::copy_n(art, N, pixels.data());
        auto *surface = SDL_CreateRGBSurfaceWithFormatFrom(pixels.data(), Size, Size, 32, Size * 4, SDL_PIXELFORMAT_RGBA32);
        if (!surface) return nullptr;
        auto *cursor = SDL_CreateColorCursor(surface, hotspot(Size), hotspot(Size));
        SDL_FreeSurface(surface);
        return cursor;
    }

    inline static constexpr std::array<int, 3> sizes{32, 48, 64};
    std::array<SDL_Cursor *, sizes.size()> cursors_{};
    SDL_Cursor *fallback_{};
    int scale_{};
    bool mouse_active_{};
    ControllerMotion motion_;
};

} // namespace at1_host_input
