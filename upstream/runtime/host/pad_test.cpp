#define SDL_MAIN_HANDLED
#include "window.hpp"
#include "window/controls_internal.hpp"
#include "window/session.hpp"
#include "window/pad_test.inl"

int main() {
    if (!initialize_pads(true)) return 1;
    initialize_input();
    host_window::g_window = SDL_CreateWindow("pad test", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED,
                                            640, 448, SDL_WINDOW_SHOWN);
    if (!host_window::g_window) {
        std::printf("SDL window: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    host_window::g_desktop.bind(host_window::g_window);
    check(SDL_GetKeyboardFocus() == host_window::g_window && host_window::g_desktop.focused(),
          "the SDL window owns keyboard focus before controller input");
    check_empty_ports();
    {
        std::vector<std::string> problems;
        keymap::parse("menu=U\n", host_window::g_keys, problems);
        check(problems.empty(), "old generated menu line accepted and ignored");
        auto key=[](SDL_Scancode code,bool down) {
            SDL_Event e{};
            e.type=down?SDL_KEYDOWN:SDL_KEYUP;
            e.key.windowID=SDL_GetWindowID(host_window::g_window);
            e.key.keysym.scancode=code;
            e.key.state=down?SDL_PRESSED:SDL_RELEASED;
            check(SDL_PushEvent(&e)==1,"queue %s %d", SDL_GetScancodeName(code), int(down));
            pump();
        };
        for(auto code:{SDL_SCANCODE_F1,SDL_SCANCODE_U}) {
            key(code,true);
            check(!host_window::window_overlay_visible() && !host_window::key_card_open() &&
                !host_window::g_port_gate[0].blocked() && !buttons(poll_state(0)),
                "%s is ignored, without showing a panel or taking input", SDL_GetScancodeName(code));
            key(code,false);
            key(SDL_SCANCODE_TAB,true);
            check(buttons(poll_state(0))==(1<<12),"Tab still reaches the game as Triangle");
            key(SDL_SCANCODE_TAB,false);
        }
        connect_first_pad();
        key(SDL_SCANCODE_T,true);
        button(0, SDL_CONTROLLER_BUTTON_Y, true);
        ps2::reset_native_input();
        ps2::latch_pads_now();
        check(!buttons(poll_state(0)), "a reset waits for fresh host input");
        pump();
        check(buttons(poll_state(0)) == (1u << 12), "held keyboard and controller share Triangle after reset");
        button(0, SDL_CONTROLLER_BUTTON_Y, false);
        check(buttons(poll_state(0)) == (1u << 12), "keyboard retains Triangle after controller release");
        key(SDL_SCANCODE_T,false);
        check(!buttons(poll_state(0)), "releasing the last source releases Triangle");
    }
    check_controllers({SDL_CONTROLLER_BUTTON_A, "A -> circle (confirm)", 13, 5},
                      {SDL_CONTROLLER_BUTTON_B, "B -> cross (cancel)", 14, 6}, host_window::window_overlay_visible);
    host_window::g_desktop.bind(nullptr);
    host_window::release_window_cursor();
    SDL_DestroyWindow(std::exchange(host_window::g_window, nullptr));
    return finish_test();
}
