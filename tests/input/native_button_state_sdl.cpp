#include "desktop_input.hpp"
#include <cassert>

int main() {
    SDL_SetHint(SDL_HINT_VIDEODRIVER,"dummy");
    assert(SDL_Init(SDL_INIT_VIDEO|SDL_INIT_EVENTS)==0);
    auto *w=SDL_CreateWindow("dialogue click ownership",0,0,640,448,0); assert(w);
    // Each simulated click has one owner. A retired generation, closed
    // panel, other screen, or expired click must not reach game input.
    for (bool cancel : {false, true}) for (unsigned fault = 0; fault < 5; ++fault) {
        desktop_input::State state;
        state.bind(w);
        state.set_focus(true);
        state.publish_environment(false, true);
        auto &bridge = desktop_input::pointer_bridge();
        bridge.publish({desktop_input::SurfaceKind::dialogue, 7, 10, true, true});
        SDL_Event e{};
        e.type = SDL_MOUSEBUTTONDOWN;
        e.button.windowID = SDL_GetWindowID(w);
        e.button.button = cancel ? SDL_BUTTON_RIGHT : SDL_BUTTON_LEFT;
        e.button.x = 320;
        e.button.y = 224;
        state.handle(e, true, false, 10);
        e.type = SDL_MOUSEBUTTONUP;
        state.handle(e, true, false, 10);
        if (fault == 1) bridge.publish({desktop_input::SurfaceKind::dialogue, 8, 10, true, true});
        if (fault == 2) bridge.publish({desktop_input::SurfaceKind::dialogue, 7, 10, false, false});
        if (fault == 3) bridge.publish({desktop_input::SurfaceKind::menu, 7, 10, true, true});
        const auto tick = fault == 4 ? 13 : 10;
        desktop_input::Snapshot expected;
        if (!fault) expected.set(cancel ? desktop_input::kPointerCancel : desktop_input::kPointerConfirm);
        assert(state.sample(tick) == expected);
        assert(state.sample(tick) == expected); // repeated read within the same tick
        assert(state.sample(tick + 1).none());
    }
    SDL_DestroyWindow(w);
    SDL_Quit();
}
