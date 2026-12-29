// Included by test_battle_desktop_pointer.py after the original AOT battle slice.
// Only SDL's input queue, game routing and battle consumer are under test here;
// this window cannot receive physical input and nothing is rendered to it.
#include "input_response_qpc.hpp"
#include "controller_button_state.hpp"
#include "at1_settings_types.hpp"
namespace ps2 {
bool native_input_replaying() { return false; }
void revoke_native_input(at1::input::Source, int) {}
void submit_native_input(at1::input::Event) { throw std::runtime_error("battle LMB leaked to pad input"); }
void reset_native_input() { desktop_input::pointer_bridge().clear(); desktop_input::keyboard_navigation().revoke(); }
}
namespace {
desktop_input::State g_desktop;
at1_host_input::InputDispatcher g_input_dispatcher;
at1_host_input::PortGate g_port_gate[2];
host_input::ControllerButtons g_pad_buttons[2];
SDL_GameController *g_pads[2]{};
keymap::Config g_keys=keymap::defaults();
int g_controls_capture=-1;
at1::settings::StatusMessage g_controls_note;
struct Settings { bool tick(Uint32, bool, bool) { return false; } } g_settings;
constexpr bool set_player_video=false;
// This fixture has no presentation worker or audio device. Both observers
// run alongside the input event without owning its focus or cancellation.
void publish_window_mode() {}
void log_window_audio_event(const SDL_WindowEvent &) {}
bool system_controls_event(const SDL_Event &) { return false; }
/* REVOKE */
/* DRAIN */
/* TRACE */
bool route_battle_input(const SDL_Event &e, bool wide) {
/* WINDOW */
/* ROUTE */
    drain_native_actions();
    return true;
}
void bind_sdl_battle(SDL_Window *window) {
    g_desktop.bind(window);
    g_keys.inputs[keymap::Square].push_back(keymap::kMouseLeft); // try to catch leakage even with a configured LMB binding
    at1_host_input::connect_desktop(g_desktop, g_keys, g_input_dispatcher);
}
void poll_sdl_battle() {
    SDL_Event e{};
    while (SDL_PollEvent(&e)) {
/* DEQUEUE */
/* ADMIT */
        route_battle_input(e, ps2::g_options.widescreen);
    }
}
void queue_sdl_window(SDL_Window *window, Uint8 kind) {
    SDL_Event e{};
    e.type=SDL_WINDOWEVENT;
    e.window.windowID=SDL_GetWindowID(window);
    e.window.event=kind;
    check(SDL_PushEvent(&e)==1,"push SDL window event");
}
void queue_sdl_click(SDL_Window *window, int x, int y) {
    SDL_Event e{};
    e.type=SDL_MOUSEBUTTONDOWN;
    e.button.windowID=SDL_GetWindowID(window);
    e.button.x=x;e.button.y=y;
    e.button.button=SDL_BUTTON_LEFT;
    e.button.state=SDL_PRESSED;
    check(SDL_PushEvent(&e)==1,"push SDL LMB down");
    e.type=SDL_MOUSEBUTTONUP;
    e.button.state=SDL_RELEASED;
    check(SDL_PushEvent(&e)==1,"push SDL LMB up");
}
}
void sdl_battle_host() {
    check(SDL_setenv("SDL_VIDEODRIVER","dummy",1)==0,"force dummy SDL video");
    check(SDL_Init(SDL_INIT_VIDEO)==0,SDL_GetError());
    check(std::string_view(SDL_GetCurrentVideoDriver())=="dummy","SDL test must not reach an OS desktop");
    auto *window=SDL_CreateWindow("battle SDL test",0,0,640,480,SDL_WINDOW_HIDDEN);
    check(window!=nullptr,SDL_GetError());
    bind_sdl_battle(window);
    queue_sdl_window(window,SDL_WINDOWEVENT_FOCUS_GAINED); // fixture focus, not OS input
    poll_sdl_battle();
    check(g_desktop.focused()&&transport.environment().focused,"fixture owns focused input publication");

    // Fill the small source mailbox and delay presentation by 25 ticks.
    // Only the displayed image has a sword at this position. The host click
    // must use that exact map, not the latest one or a generic pad binding.
    birth();
    for(int i=0;i<8;++i){render_sword(130);post_picture();}
    render_sword();const auto backlog=post_picture();
    for(int i=0;i<25;++i){render_sword(130);post_picture();}
    check(present_result(backlog,true),"delayed battle ACK lost");co.frame_boundary(ram());
    const auto delayed=dispatch_count;
    queue_sdl_click(window,300,200);poll_sdl_battle();accept();
    check(dispatch_count==delayed+1&&ld16(A+598)==0&&ld16(A+606)==0,"SDL delayed picture did not dispatch the displayed sword");
    sealed.clear();

    birth();present();
    // EE has already posted the replacement when latest-picture retires the
    // superseded token (not shown) and then presents the new one.
    render_sword();const auto superseded=post_picture();
    render_sword(130);const auto replacement=post_picture();
    check(present_result(superseded,false),"retire superseded SDL picture");
    co.frame_boundary(ram());
    check(present_result(replacement,true),"SDL replacement ACK lost after supersession");
    co.frame_boundary(ram());
    const auto before=dispatch_count;
    queue_sdl_click(window,440,200);poll_sdl_battle();accept();
    check(dispatch_count==before+1&&ld16(A+598)==0&&ld16(A+606)==0,"SDL LMB did not reach original command consumer");
    Cpu c{};c.budget=100000;c.r[4].w[0]=A;c.r[29].w[0]=SP;c.r[31].w[0]=0x77777770;
    attack_native(c,0,0);
    check(native_stage==6,"original Attack -> native target6 transition");

    target_birth();
    target_present(0,true,true,true,true,1u);
    auto setter_before=target_setters;
    const auto viewport=transport.environment().viewport_revision;
    queue_sdl_window(window,SDL_WINDOWEVENT_ENTER); // SDL may queue this just before a real first click
    queue_sdl_click(window,320,155);
    queue_sdl_window(window,SDL_WINDOWEVENT_EXPOSED); // or a non-geometric notice after a click
    poll_sdl_battle();target_accept();
    check(target_setters==setter_before+1&&target_plan().committed_at(0)==202&&target_plan().committed().size()==1,
          "unchanged SDL window notices discarded the acknowledged battle target click");
    check(transport.environment().viewport_revision==viewport,"unchanged SDL window notices changed the viewport identity");

    // A real admission barrier still invalidates a queued click even when both
    // SDL events are drained before the original EE consumer is scheduled.
    target_birth();target_present(0,true);setter_before=target_setters;
    queue_sdl_click(window,320,155);queue_sdl_window(window,SDL_WINDOWEVENT_FOCUS_LOST);
    poll_sdl_battle();target_accept();
    check(target_setters==setter_before&&target_plan().committed().size()==0,"focus loss replayed an in-flight battle click");
    g_port_gate[0].deliver(true,true); // model the normal neutral controller sample after focus recovery
    queue_sdl_window(window,SDL_WINDOWEVENT_FOCUS_GAINED);poll_sdl_battle();
    target_birth();target_present(0,true);setter_before=target_setters;
    queue_sdl_click(window,320,155);poll_sdl_battle();
    SDL_SetWindowSize(window,800,600);
    queue_sdl_window(window,SDL_WINDOWEVENT_SIZE_CHANGED);poll_sdl_battle();target_accept();
    check(target_setters==setter_before&&target_plan().committed().size()==0,"real SDL resize replayed an in-flight battle click");

    // The fresh post-resize presentation really is usable at the new geometry.
    target_present(0,true);
    queue_sdl_click(window,400,194);poll_sdl_battle();target_accept();
    check(target_setters==setter_before+1&&target_plan().committed_at(0)==202&&target_plan().committed().size()==1,"fresh post-resize ACK refused battle click");
    transport.set_event_sink({});
    g_desktop.bind(nullptr);SDL_DestroyWindow(window);SDL_Quit();
    std::cout<<"SDL queued LMB -> original Attack0 -> original target commit enemy202/count1 PASS\n";
}
