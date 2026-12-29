#include "window/session.hpp"
#include "window/audio.hpp"
#include "window/input_diagnostics.hpp"
#include "controls_internal.hpp"
#include "ps2/system.hpp"
#include "ps2/video.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include "keyboard_policy.hpp"
#include "at1_native_controller.hpp"
#include <optional>
#include "window/controller_ports.hpp"
#include "window/pad_script.hpp"
#include "../input_response_qpc.hpp"
#include "window/audio_state.hpp"

namespace host_window {

at1_host_input::Activity g_input_activity;
desktop_input::State g_desktop;
at1_host_input::InputDispatcher g_input_dispatcher(SDL_SCANCODE_SPACE);
void revoke_gameplay_actions() {
    g_input_dispatcher.revoke_gameplay();
    // Invalidate already transferred taps before the next game tick.
    ps2::reset_native_input();
}
void suspend_gameplay() {
    // set_focus(false) already retired the desktop owner.
    for (auto &gate : g_port_gate) gate.suspend();
    for (auto &buttons : g_pad_buttons) buttons.suppress();
    revoke_gameplay_actions();
    if (g_controls_capture >= 0) {
        g_controls_capture = -1;
        g_controls_note = at1::settings::StatusCode::binding_cancelled;
    }
}
at1_host_input::PortGate g_port_gate[2];
// A new physical controller releases independently of the shared keyboard port.
at1_host_input::PortGate g_connection_gate[2];
host_input::ControllerButtons g_pad_buttons[2];
std::uint16_t g_pad_triggers[2]{};
at1_host_input::Cursor g_cursor;

// the keyboard drives the first controller port along with the first game controller, a second one is player 2
SDL_GameController *g_pads[2] = {};
// PS2_PAD_LOG=1 prints every change of what the two controller ports send to the game, and every rumble request
bool g_pad_log = false;
std::uint8_t axis(SDL_GameController *pad, SDL_GameControllerAxis a) {
    const int v = SDL_GameControllerGetAxis(pad, a);
    return host_input::raw_axis(v);
}

void rumble(int port) {
    update_rumble(g_pads[port], port, true, g_pad_log);
}

void open_pad(int device) {
    host_input::open_controller(g_pads, device, [](int port) {
        g_connection_gate[port].suspend();
        g_pad_buttons[port].reset();
        g_pad_triggers[port] = 0;
    });
}

void open_available_pads() { host_input::open_available(g_pads, open_pad); }

bool close_pad(SDL_JoystickID id) {
    return host_input::close_controller(g_pads, id, g_pad_log, [](int port) {
        g_connection_gate[port].suspend();
        g_pad_buttons[port].reset();
        g_pad_triggers[port] = 0;
        g_input_dispatcher.revoke(at1::input::Source::controller, unsigned(port));
        ps2::revoke_native_input(at1::input::Source::controller, port);
        if (port == 0) g_input_activity.disconnected();
    });
}

void controller_button_event(const SDL_Event &event, bool allowed) {
    const bool button=event.type==SDL_CONTROLLERBUTTONDOWN || event.type==SDL_CONTROLLERBUTTONUP;
    const bool trigger=event.type==SDL_CONTROLLERAXISMOTION &&
        (event.caxis.axis==SDL_CONTROLLER_AXIS_TRIGGERLEFT || event.caxis.axis==SDL_CONTROLLER_AXIS_TRIGGERRIGHT);
    if(!button && !trigger)return;
    const auto id=button?event.cbutton.which:event.caxis.which;
    const int port = host_input::find_port(g_pads, id);
    if (port < 0) return;
    allowed=allowed && !g_connection_gate[port].blocked();
    if(button) {
        const auto mask=at1_host_input::pad_mask(SDL_GameControllerButton(event.cbutton.button));
        g_pad_buttons[port].event(mask,event.type==SDL_CONTROLLERBUTTONDOWN,allowed && !g_port_gate[port].blocked());
    } else {
        const auto mask=event.caxis.axis==SDL_CONTROLLER_AXIS_TRIGGERLEFT?kL2:kR2;
        if(event.caxis.value>host_input::trigger_threshold)g_pad_triggers[port]|=mask;else g_pad_triggers[port]&=~mask;
    }
    const auto held=g_pad_buttons[port].held();
    if(allowed && !g_port_gate[port].blocked())
        g_input_dispatcher.controller(unsigned(port), std::uint16_t(held | g_pad_triggers[port]), event.common.timestamp);
}

static host_input::PadScript g_script;

void load_pad_script(const std::string &path) {
    g_script.load(path, host_input::PadScript::Mode::windowed);
}

// the keyboard and the mouse as the first controller
void read_keyboard(std::uint16_t &pressed, std::uint8_t &lx, std::uint8_t &ly, std::uint8_t &rx, std::uint8_t &ry) {
    if(g_controls_capture>=0)return;
    const auto frame = ps2::frames_run();
    const auto actions = desktop_input::resolve_actions(g_keys, g_desktop.sample(frame));
    const auto any = [&](int action) { return actions.down.test(action); };
    auto &keyboard = desktop_input::keyboard_navigation();
    const bool native_menu = keyboard.fresh(frame) && keyboard.active(frame, desktop_input::pointer_bridge().environment());
    g_input_dispatcher.set_menu_navigation(g_keys,native_menu,SDL_GetTicks());
    pressed |= native_menu ? at1_host_input::menu_keyboard_buttons(actions) : desktop_input::project_source_pad(actions);
    // two opposite keys together cancel each other
    const int ldx = (any(keymap::LeftRight) ? 1 : 0) - (any(keymap::LeftLeft) ? 1 : 0);
    const int ldy = (any(keymap::LeftDown) ? 1 : 0) - (any(keymap::LeftUp) ? 1 : 0);
    const int rdx = (any(keymap::RightRight) ? 1 : 0) - (any(keymap::RightLeft) ? 1 : 0);
    const int rdy = (any(keymap::RightDown) ? 1 : 0) - (any(keymap::RightUp) ? 1 : 0);
    if(!native_menu)push_stick(ldx, ldy, lx, ly);
    push_stick(rdx, rdy, rx, ry);
}

void poll_port(int port) {
    static bool plugged[2] = {};
    SDL_GameController *pad = g_pads[port];
    if (port > 0 && plugged[port] != (pad != nullptr)) {
        plugged[port] = pad != nullptr;
        ps2::set_pad_connected(port, plugged[port]);
    }
    const bool game_allowed = g_controls_capture<0 && (g_desktop.focused() || scripted_pads());
    ps2::at1_native_controller::Sample sample;
    auto &[rx, ry, lx, ly] = sample.axes;
    auto &pressed = sample.buttons;
    if (port == 0) read_keyboard(pressed, lx, ly, rx, ry);
    const auto controller = host_input::sample_controller(
        pad, g_connection_gate[port], g_pad_buttons[port], game_allowed && !g_port_gate[port].blocked(),
        ps2::frames_run(), at1_host_input::pad_mask, axis,
        [](int value, std::uint16_t) { return host_input::linear_pressure(value); },
        sample, {kL2, sample.l2}, {kR2, sample.r2});
    if (!controller.ready) g_pad_triggers[port] = 0;
    // Real devices do not control the game behind another application. The
    // explicit scripted-controller test retains its documented background mode.
    if (!g_port_gate[port].deliver(game_allowed, at1_host_input::neutral(pressed, lx, ly, rx, ry))) {
        // The neutral event can be lost while unfocused or owned by Controls.
        // Re-arm stick hints only once a physical poll has released the gate.
        if (port == 0 && !g_port_gate[0].blocked()) g_input_activity.rearm_motion();
        sample = {};
    } else {
        rumble(port);  // while the game waits its rumble is not sent again, so it stops after 200 ms
    }
    // Reconcile missed device events through the same
    // action producer. Keyboard and pointer own separate contributions.
    const bool admitted=game_allowed && !g_port_gate[port].blocked();
    if(controller.ready && admitted) {
        g_pad_triggers[port]=controller.buttons&(kL2|kR2);
        g_input_dispatcher.controller(unsigned(port),controller.buttons,SDL_GetTicks());
    } else {
        g_input_dispatcher.revoke(at1::input::Source::controller,unsigned(port),SDL_GetTicks());
    }
    static std::optional<ps2::at1_native_controller::Sample> last[2];
    if (sample == last[port]) return;
    last[port] = sample;
    if (g_pad_log) host_input::log_pad(port, sample);
    ps2::set_pad_pressure(8, sample.l2, port);
    ps2::set_pad_pressure(9, sample.r2, port);
    // Button edges are delivered by drain_native_actions(), never overwritten
    // by this later aggregate snapshot.
    ps2::set_pad_axis(0, rx, port);
    ps2::set_pad_axis(1, ry, port);
    ps2::set_pad_axis(2, lx, port);
    ps2::set_pad_axis(3, ly, port);
}

void drain_native_actions() {
    static const at1_host_input::InputDispatcher::Sinks sinks{
        [](const desktop_input::PointerDispatch &command) {
            const bool accepted=!ps2::native_input_replaying() &&
                desktop_input::pointer_bridge().submit(command,ps2::frames_run());
#ifdef _WIN32
            if (at1_input_response::event_tick && command.command.action==desktop_input::PointerAction::activate) {
                const auto &c=command.command;
                at1_input_response::add(at1_input_response::dispatch,{at1_input_response::event_tick,c.frame,c.presented_frame,
                    c.generation,std::uint32_t(c.x),std::uint32_t(c.y),unsigned(accepted),c.visual_camera.source_sample});
            }
#endif
            return accepted;
        },
        [](at1::input::Source source,unsigned port) { ps2::revoke_native_input(source,port); },
        [](const at1::input::Event &event) { ps2::submit_native_input(event); },
        [](at1::input::Source source,unsigned) {
            if (source!=at1::input::Source::pointer) desktop_input::pointer_bridge().cancel_hover();
            if(source==at1::input::Source::controller) {
                if(g_pads[0])ps2::at1_input_prompts::accepted_input(at1_host_input::family(
                    SDL_GameControllerGetType(g_pads[0]),SDL_GetHintBoolean(SDL_HINT_GAMECONTROLLER_USE_BUTTON_LABELS,SDL_TRUE)));
            } else if(source==at1::input::Source::desktop || source==at1::input::Source::pointer || source==at1::input::Source::navigation) {
                ps2::at1_input_prompts::accepted_input(ps2::at1_input_prompts::Device::keyboard_mouse);
            }
        }
    };
    g_input_dispatcher.dispatch(sinks);
}

void poll() {
    show_speed(g_pipe);
    window_stage("window thread: starting a pass of poll()");
    const bool focused=g_window && SDL_GetKeyboardFocus()==g_window;
    const bool lost_focus = g_desktop.focused() && !focused;
    g_desktop.set_focus(focused);
    if (lost_focus) suspend_gameplay();
    g_settings.tick(SDL_GetTicks(),g_desktop.focused(),set_player_video);
    service_system_settings();

    g_desktop.publish_environment(ps2::g_options.widescreen, !g_port_gate[0].blocked());
    if (scripted_pads()) g_script.play();
    ps2::quick_watchdog();
    take_key_card_answer();
    SDL_Event e;
    while (timed_poll_event(e)) {
#ifdef _WIN32
        const auto input_dequeue=e.type==SDL_MOUSEBUTTONDOWN && e.button.button==SDL_BUTTON_LEFT &&
            at1_input_response::enabled() ? at1_input_response::qpc() : 0;
        const auto input_frame=input_dequeue ? ps2::frames_run() : 0;
#endif
        window_stage("handling a window event");
        const EventTimer event_timer{e.type};
        if ((desktop_input::desktop_event(e)||e.type==SDL_WINDOWEVENT) && !g_desktop.owns(e)) continue;
        // Menu/capture handlers run before State::handle. Apply the same
        // physical DOWN guard here so a repeated click can't activate a new page.
        if (e.type == SDL_MOUSEBUTTONDOWN && g_desktop.mouse_held(e.button.button)) continue;
        if (e.type == SDL_WINDOWEVENT) {
            publish_window_mode();
            log_window_audio_event(e.window);
        }
#ifdef _WIN32
        struct ResetInputQaEvent { ~ResetInputQaEvent() {at1_input_response::event_tick=0;} } reset_scope;
        if (input_dequeue && at1_input_response::includes(input_frame)) {
            at1_input_response::event_tick=input_dequeue;
            at1_input_response::add(at1_input_response::mouse,{input_dequeue,input_frame,e.button.timestamp,
                std::uint32_t(e.button.x),std::uint32_t(e.button.y),unsigned(g_desktop.focused()),
                e.button.windowID,e.button.which});
        }
#endif
        if (e.type == SDL_WINDOWEVENT) {
            // Update focus and drawable once, before the cursor, controller
            // and menu handlers observe this window event.
            g_desktop.handle(e, !g_port_gate[0].blocked(), ps2::g_options.widescreen, ps2::frames_run());
            if(e.window.event==SDL_WINDOWEVENT_FOCUS_LOST||e.window.event==SDL_WINDOWEVENT_MINIMIZED) {
                g_settings.tick(SDL_GetTicks(),false,set_player_video);
                suspend_gameplay();
            }
        }
        if (e.type == SDL_QUIT) {
            if (!admit_card_shutdown()) continue;
            ps2::halt("window closed");
        }
        const auto cursor_pad = controller_input(e) && !g_connection_gate[0].blocked() &&
            !g_port_gate[0].blocked() ? controller_id(g_pads[0]) : -1;
        g_cursor.event(e, SDL_GetWindowID(g_window), g_desktop.focused(), cursor_pad);
        controller_button_event(e, g_controls_capture<0 && (g_desktop.focused() || scripted_pads()));
        const bool menu_owned = system_controls_event(e);
        drain_native_actions();
        if (menu_owned) {
            if (e.type != SDL_WINDOWEVENT) g_desktop.handle(e, false, ps2::g_options.widescreen, ps2::frames_run());
            drain_native_actions();
            continue;
        }
        g_desktop.validate_pointer_pulses(ps2::frames_run());
        if (e.type != SDL_WINDOWEVENT) g_desktop.handle(e, !g_port_gate[0].blocked(), ps2::g_options.widescreen, ps2::frames_run());
        if (e.type == SDL_CONTROLLERAXISMOTION) {
            const auto pad_id = controller_id(g_pads[0]);
            const auto pad_family = g_pads[0] ? at1_host_input::family(SDL_GameControllerGetType(g_pads[0]),
                SDL_GetHintBoolean(SDL_HINT_GAMECONTROLLER_USE_BUTTON_LABELS, SDL_TRUE)) : ps2::at1_input_prompts::Device::unknown_pad;
            g_input_activity.motion(e, pad_id, pad_family, !g_port_gate[0].blocked() &&
                !g_connection_gate[0].blocked() && (g_desktop.focused() || scripted_pads()));
        }
        drain_native_actions();
        if (keyboard_policy::host_keydown(e, SDL_GetWindowID(g_window), g_desktop.focused())) {
            const auto key = e.key.keysym.scancode;
            if (is_help_key(key))
                show_key_card((std::string("key ") + SDL_GetScancodeName(key) + " went down").c_str());
            handle_hotkey(key);
        }
        if (e.type == SDL_WINDOWEVENT && (e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED || e.window.event == SDL_WINDOWEVENT_EXPOSED) && window_overlay_visible())
            paint_notice();
        if (e.type == SDL_WINDOWEVENT && (e.window.event == SDL_WINDOWEVENT_FOCUS_GAINED || e.window.event == SDL_WINDOWEVENT_FOCUS_LOST)) {
            if (e.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) {
                g_focus_gained_ticks = SDL_GetTicks();
                reload_keys_if_changed();
            }
            refresh_cursor();
        }

        if (e.type == SDL_AUDIODEVICEADDED || e.type == SDL_AUDIODEVICEREMOVED) audio_device_event(e.adevice);
        host_input::device_event(e, open_pad, close_pad, open_available_pads);
    }
    if(g_controls_capture>=0&&g_controls_wait_release) {
        int count=0;const auto *keys=SDL_GetKeyboardState(&count);
        bool held=SDL_GetMouseState(nullptr,nullptr)!=0;
        for(int i=0;i<count;++i)held|=keys[i]!=0;
        for(auto *pad:g_pads)if(pad)for(int b=SDL_CONTROLLER_BUTTON_A;b<=SDL_CONTROLLER_BUTTON_DPAD_RIGHT;++b)
            held|=SDL_GameControllerGetButton(pad,SDL_GameControllerButton(b))!=0;
        if(!held)g_controls_wait_release=false;
    }
    if(g_pipe)g_pipe->request_muted(g_live_video.audio_background==1&&!g_desktop.focused());
    if(!ps2::halted())recover_audio_device(); // after draining events; never from the device callback
    const ControllerTimer timer;
    poll_port(0);
    poll_port(1);
    drain_native_actions();
    g_cursor.update(g_window);
    show_notice();
}

bool scripted_pads() { return !g_script.empty(); }

void release_window_cursor() { g_cursor.release(); }

} // namespace host_window

using namespace host_window;

void initialize_input() {
    at1_host_input::connect_desktop(g_desktop, g_keys, g_input_dispatcher);
    g_desktop.set_resize_sink([](int width, int height) {
        if (g_gpu_present) g_graphics.invoke([&] {
            ps2::resize_window(static_cast<std::uint32_t>(width),static_cast<std::uint32_t>(height));
        });
    });
}
