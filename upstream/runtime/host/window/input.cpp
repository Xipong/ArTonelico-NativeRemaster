#include "session.hpp"
#include "audio.hpp"
#include "diagnostics.hpp"
#include "controls_internal.hpp"
#include "ps2/system.hpp"
#include "ps2/os.hpp"
#include "ps2/hitch.hpp"
#include "ps2/video.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include "../keyboard_policy.hpp"
#include "../virtual_pad.hpp"
#include "../input_response_qpc.hpp"
#include "audio_state.hpp"

namespace host_window {

at1_host_input::Activity g_input_activity;
desktop_input::State g_desktop;
at1_host_input::InputDispatcher g_input_dispatcher(SDL_SCANCODE_SPACE);
void revoke_gameplay_actions() {
    g_input_dispatcher.revoke_gameplay();
    // Invalidate already transferred taps before a paused/menu frame can run.
    ps2::reset_native_input();
}
void suspend_gameplay(bool focus_lost) {
    // set_focus(false) already retired the desktop owner. Menu transitions
    // retain physical holds until release, but revoke the same queued actions.
    if (!focus_lost) g_desktop.suppress();
    for (auto &gate : g_port_gate) gate.suspend();
    for (auto &buttons : g_pad_buttons) buttons.suppress();
    revoke_gameplay_actions();
    if (!focus_lost) return;
    if (g_controls_capture >= 0) {
        g_controls_capture = -1;
        g_controls_note = at1::settings::StatusCode::binding_cancelled;
    }
    if (g_menu.capturing()) {
        g_menu.stop_capture();
        g_key_note = "Focus lost: binding unchanged.";
        menu_paint();
    }
}
at1_host_input::PortGate g_port_gate[2];
// A new physical controller releases independently of the shared keyboard port.
at1_host_input::PortGate g_connection_gate[2];
at1_host_input::ControllerButtons g_pad_buttons[2];
std::uint16_t g_pad_triggers[2]{};
at1_host_input::Cursor g_cursor;

// the keyboard drives the first controller port along with the first game controller, a second one is player 2
SDL_GameController *g_pads[2] = {};
// PS2_PAD_LOG=1 prints every change of what the two controller ports send to the game, and every rumble request
bool g_pad_log = false;
std::uint8_t axis(SDL_GameController *pad, SDL_GameControllerAxis a) {
    const int v = SDL_GameControllerGetAxis(pad, a);
    return static_cast<std::uint8_t>(std::clamp((v + 32768) >> 8, 0, 255));
}

void rumble(int port) {
    static double last_strong[2] = {};
    static bool last_weak[2] = {};
    static Uint32 sent[2] = {};
    SDL_GameController *pad = g_pads[port];
    if (!pad) return;
    const std::uint16_t motors = ps2::pad_rumble(port);
    const double strong = (motors >> 8) < 16 ? 0.0 : std::sqrt((motors >> 8) / 255.0);
    const bool weak = motors & 1u;
    const Uint32 now = SDL_GetTicks();
    if (std::fabs(strong - last_strong[port]) <= 0.08 && weak == last_weak[port] && (!(strong > 0.0 || weak) || now - sent[port] < 100)) return;
    if (g_pad_log && (strong != last_strong[port] || weak != last_weak[port]))
        std::fprintf(stderr, "[pad] frame %llu port %d rumble: large motor %u, small motor %s\n", static_cast<unsigned long long>(ps2::frames_run()), port + 1,
                     motors >> 8, weak ? "on" : "off");
    last_strong[port] = strong;
    last_weak[port] = weak;
    sent[port] = now;
    SDL_GameControllerRumble(pad, static_cast<Uint16>(strong * 65535.0), weak ? 0xFFFF : 0, strong > 0.0 || weak ? 200 : 0);
}

const char *pad_kind(SDL_GameController *pad) {
    switch (SDL_GameControllerGetType(pad)) {
    case SDL_CONTROLLER_TYPE_XBOX360: return "Xbox 360";
    case SDL_CONTROLLER_TYPE_XBOXONE: return "Xbox One/Series";
    case SDL_CONTROLLER_TYPE_PS3: return "DualShock 3";
    case SDL_CONTROLLER_TYPE_PS4: return "DualShock 4";
    case SDL_CONTROLLER_TYPE_PS5: return "DualSense";
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO: return "Switch Pro";
    case SDL_CONTROLLER_TYPE_VIRTUAL: return "virtual";
    default: return "generic";
    }
}

const char *or_unknown(const char *name) { return name ? name : "a controller"; }

// Only deflections past the activation threshold count as a held direction
// at menu entry, focus regain or reconnect. The smaller neutral threshold is
// for hysteresis once a direction has already been recognized.
constexpr int menu_stick_direction(int value) {
    return value < -20000 ? -1 : value > 20000 ? 1 : 0;
}

int step_menu_stick(int value, int &was) {
    const int direction = menu_stick_direction(value);
    const int now = direction ? direction : (std::abs(value) < 8000 ? 0 : was);
    const int step = now != was ? now : 0;
    was = now;
    return step;
}

void sync_menu_stick() {
    g_stick_step = g_pads[0] ? menu_stick_direction(SDL_GameControllerGetAxis(g_pads[0], SDL_CONTROLLER_AXIS_LEFTY)) : 0;
}

// a new controller takes the first free port, the second one plugs in player 2
void open_pad(int device) {
    const SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(device);
    for (SDL_GameController *pad : g_pads)
        if (pad && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pad)) == id) return;
    for (int port = 0; port < 2; ++port)
        if (!g_pads[port]) {
            g_pads[port] = SDL_GameControllerOpen(device);
            g_connection_gate[port].suspend();
            g_port_gate[port].reset_select();
            g_pad_buttons[port].reset();
            g_pad_triggers[port]=0;
            if (port == 0) sync_menu_stick();
            if (g_pads[port]) std::fprintf(stderr, "[pad] %s (%s) in port %d\n", or_unknown(SDL_GameControllerName(g_pads[port])), pad_kind(g_pads[port]), port + 1);
            else std::fprintf(stderr, "[pad] cannot open controller %d: %s\n", device, SDL_GetError());
            return;
        }
    std::fprintf(stderr, "[pad] %s is waiting: both ports have a controller\n", or_unknown(SDL_GameControllerNameForIndex(device)));
}

// A controller that arrived with both ports occupied won't emit a second
// ADDED event when a slot frees up. Recheck attached devices, without moving
// a controller that already owns a port.
void open_available_pads() {
    for (int device=0; device<SDL_NumJoysticks() && (!g_pads[0] || !g_pads[1]); ++device)
        if (SDL_IsGameController(device)) open_pad(device);
}

bool close_pad(SDL_JoystickID id) {
    for (int port = 0; port < 2; ++port) {
        SDL_GameController *&pad = g_pads[port];
        if (!pad || SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pad)) != id) continue;
        std::fprintf(stderr, "[pad] %s unplugged from port %d\n", or_unknown(SDL_GameControllerName(pad)), port + 1);
        SDL_GameControllerClose(pad);
        pad = nullptr;
        g_connection_gate[port].suspend();
        g_pad_buttons[port].reset();
        g_pad_triggers[port]=0;
        if (port == 0) g_stick_step = 0;
        g_port_gate[port].reset_select();
        g_input_dispatcher.revoke(at1::input::Source::controller,unsigned(port));
        ps2::revoke_native_input(at1::input::Source::controller,port);
        if (port == 0) g_input_activity.disconnected();
        return true;
    }
    return false;
}

void controller_button_event(const SDL_Event &event, bool allowed) {
    const bool button=event.type==SDL_CONTROLLERBUTTONDOWN || event.type==SDL_CONTROLLERBUTTONUP;
    const bool trigger=event.type==SDL_CONTROLLERAXISMOTION &&
        (event.caxis.axis==SDL_CONTROLLER_AXIS_TRIGGERLEFT || event.caxis.axis==SDL_CONTROLLER_AXIS_TRIGGERRIGHT);
    if(!button && !trigger)return;
    const auto id=button?event.cbutton.which:event.caxis.which;
    for (int port = 0; port < 2; ++port) {
        if (!g_pads[port] || SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(g_pads[port])) != id) continue;
        allowed=allowed && !g_connection_gate[port].blocked();
        if(button) {
            const auto mask=at1_host_input::pad_mask(SDL_GameControllerButton(event.cbutton.button));
            g_pad_buttons[port].event(mask,event.type==SDL_CONTROLLERBUTTONDOWN,allowed && !g_port_gate[port].blocked());
        } else {
            const auto mask=event.caxis.axis==SDL_CONTROLLER_AXIS_TRIGGERLEFT?kL2:kR2;
            if(event.caxis.value>2000)g_pad_triggers[port]|=mask;else g_pad_triggers[port]&=~mask;
        }
        const auto held=g_pad_buttons[port].held();
        // Feed BOTH Select edges into its deferred policy; a complete tap can
        // be absent from SDL's final device snapshot after an event backlog.
        const bool select=g_port_gate[port].select((held&kSelect)!=0,(held&kStart)!=0,
            event.common.timestamp,allowed);
        if(allowed && !g_port_gate[port].blocked())
            g_input_dispatcher.controller(unsigned(port),std::uint16_t((held&~kSelect)|g_pad_triggers[port]|(select?kSelect:0)),event.common.timestamp);
        return;
    }
}

// --- PS2_PAD_SCRIPT: virtual controllers, to test without hardware ---
//
// PS2_PAD_SCRIPT=<file> plugs in virtual game controllers (SDL's virtual joysticks, which go through the same game controller
// code as a real pad) and plays a sequence on them, one step per line, at a video frame of the game:
//   <frame> plug <n>                          plugs in virtual controller n (0 to 3)
//   <frame> unplug <n>                        pulls it out again
//   <frame> button <n> <name> <frames>        holds a button: a b x y back guide start leftstick rightstick leftshoulder
//                                             rightshoulder dpup dpdown dpleft dpright
//   <frame> axis <n> <name> <value> <frames>  holds a stick or a trigger: leftx lefty rightx righty from -32768 to 32767 (0 is
//                                             the middle, negative is left or up), lefttrigger righttrigger from 0 to 32767
// Lines starting with # are comments. Controller input then counts while the window is in the background too, so a test
// does not depend on which window has the focus.
struct Step {
    enum Kind { kPlug, kUnplug, kButton, kAxis };
    std::uint64_t frame = 0, frames = 0;
    Kind kind = kPlug;
    int pad = 0, control = 0, value = 0;
};

struct Hold {
    std::uint64_t until = 0;
    int pad = 0, control = 0;
    bool axis = false;
};

struct VirtualPad {
    SDL_Joystick *joystick = nullptr;
    Uint16 low = 0, high = 0;
};

std::uint64_t g_script_extra = 0;
std::vector<Step> g_script;
std::size_t g_next_step = 0;
std::vector<Hold> g_holds;
VirtualPad g_virtual[4];

int SDLCALL virtual_rumble(void *user, Uint16 low, Uint16 high) {
    const int n = static_cast<int>(reinterpret_cast<std::intptr_t>(user));
    VirtualPad &v = g_virtual[n];
    if (low != v.low || high != v.high)
        std::fprintf(stderr, "[pad] frame %llu virtual controller %d rumbles: low %u high %u\n", static_cast<unsigned long long>(ps2::frames_run()), n, low, high);
    v.low = low;
    v.high = high;
    return 0;
}

Sint16 raw_axis(int control, int value) {
    // the game controller layer maps a trigger's whole joystick range onto 0..32767, so a trigger at rest is the joystick minimum
    if (control == SDL_CONTROLLER_AXIS_TRIGGERLEFT || control == SDL_CONTROLLER_AXIS_TRIGGERRIGHT)
        return at1_host_input::virtual_trigger_axis(value);
    return static_cast<Sint16>(std::clamp(value, -32768, 32767));
}

void load_pad_script(const std::string &path) {
    std::FILE *f = ps2::os::open(path, "r");
    if (!f) {
        std::fprintf(stderr, "[pad] cannot read %s\n", path.c_str());
        return;
    }
    char line[256];
    int number = 0;
    while (std::fgets(line, sizeof line, f)) {
        ++number;
        char what[32] = {}, name[32] = {};
        unsigned long long frame = 0, frames = 0;
        int pad = 0, value = 0;
        if (line[0] == '#') continue;
        const int fields = std::sscanf(line, "%llu %31s %d %31s", &frame, what, &pad, name);
        if (fields <= 0) continue;
        Step step;
        step.frame = frame;
        step.pad = pad;
        const std::string w = what;
        bool ok = fields >= 3 && pad >= 0 && pad < 4;
        if (ok && (w == "plug" || w == "unplug")) step.kind = w == "plug" ? Step::kPlug : Step::kUnplug;
        else if (ok && w == "button" && std::sscanf(line, "%*u %*s %*d %*s %llu", &frames) == 1) {
            step.kind = Step::kButton;
            step.control = SDL_GameControllerGetButtonFromString(name);
            ok = step.control != SDL_CONTROLLER_BUTTON_INVALID;
        } else if (ok && w == "axis" && std::sscanf(line, "%*u %*s %*d %*s %d %llu", &value, &frames) == 2) {
            step.kind = Step::kAxis;
            step.control = SDL_GameControllerGetAxisFromString(name);
            step.value = value;
            ok = step.control != SDL_CONTROLLER_AXIS_INVALID;
        } else ok = false;
        if (!ok) {
            std::fprintf(stderr, "[pad] %s line %d is not a step: %s", path.c_str(), number, line);
            continue;
        }
        step.frames = frames;
        g_script.push_back(step);
    }
    std::fclose(f);
    std::stable_sort(g_script.begin(), g_script.end(), [](const Step &a, const Step &b) { return a.frame < b.frame; });
    std::fprintf(stderr, "[pad] playing %zu steps from %s on virtual controllers\n", g_script.size(), path.c_str());
}

void plug_virtual(int n, bool on) {
    VirtualPad &v = g_virtual[n];
    if (on == (v.joystick != nullptr)) return;
    if (!on) {
        at1_host_input::detach_virtual_pad(v.joystick);
        return;
    }
    static constexpr const char *names[] = {"ps2run virtual controller 0", "ps2run virtual controller 1",
                                             "ps2run virtual controller 2", "ps2run virtual controller 3"};
    v.joystick = at1_host_input::attach_virtual_pad(names[n], reinterpret_cast<void *>(static_cast<std::intptr_t>(n)), virtual_rumble);
    if (!v.joystick)
        std::fprintf(stderr, "[pad] cannot attach virtual controller %d: %s\n", n, SDL_GetError());
}

// runs before SDL reads its events, which apply the values set here (and bring the plug and unplug events)
void play_pad_script() {
    static Uint32 last_ticks = SDL_GetTicks(), menu_ms = 0;
    const Uint32 ticks = SDL_GetTicks();
    if (g_menu.is_open()) {
        menu_ms += ticks - last_ticks;
        g_script_extra += menu_ms / 17;  // about one frame of the script per 1/60 s while the game waits
        menu_ms %= 17;
    }
    last_ticks = ticks;
    const std::uint64_t now = ps2::frames_run() + g_script_extra;
    for (auto h = g_holds.begin(); h != g_holds.end();) {
        if (now < h->until) {
            ++h;
            continue;
        }
        if (SDL_Joystick *j = g_virtual[h->pad].joystick) {
            if (h->axis) SDL_JoystickSetVirtualAxis(j, h->control, raw_axis(h->control, 0));
            else SDL_JoystickSetVirtualButton(j, h->control, SDL_RELEASED);
        }
        h = g_holds.erase(h);
    }
    for (; g_next_step < g_script.size() && g_script[g_next_step].frame <= now; ++g_next_step) {
        const Step &s = g_script[g_next_step];
        if (s.kind == Step::kPlug || s.kind == Step::kUnplug) {
            plug_virtual(s.pad, s.kind == Step::kPlug);
            continue;
        }
        SDL_Joystick *j = g_virtual[s.pad].joystick;
        if (!j) {
            std::fprintf(stderr, "[pad] frame %llu: virtual controller %d is not plugged in\n", static_cast<unsigned long long>(now), s.pad);
            continue;
        }
        if (s.kind == Step::kAxis) SDL_JoystickSetVirtualAxis(j, s.control, raw_axis(s.control, s.value));
        else SDL_JoystickSetVirtualButton(j, s.control, SDL_PRESSED);
        g_holds.push_back(Hold{now + s.frames, s.pad, s.control, s.kind == Step::kAxis});
    }
}

// A stick pushed by keys: all the way in a direction; two keys make a diagonal that is as far from the middle as a straight push
// (not 1.4 times as far, which the game would take as a push past the stick's circle).
void push_stick(int dx, int dy, std::uint8_t &x, std::uint8_t &y) {
    const bool diagonal = dx != 0 && dy != 0;
    if (dx) x = diagonal ? static_cast<std::uint8_t>(0x80 + dx * 90) : (dx < 0 ? 0x00 : 0xFF);
    if (dy) y = diagonal ? static_cast<std::uint8_t>(0x80 + dy * 90) : (dy < 0 ? 0x00 : 0xFF);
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
    const bool game_allowed = g_controls_capture<0 && !g_menu.is_open() && (g_desktop.focused() || scripted_pads());
    bool physical_select = false;
    std::uint16_t pressed = 0, controller_buttons = 0;
    std::uint8_t l2 = 0xFF, r2 = 0xFF;
    std::uint8_t lx = 0x80, ly = 0x80, rx = 0x80, ry = 0x80;
    if (port == 0) read_keyboard(pressed, lx, ly, rx, ry);
    const bool pad_ready = [&] {
        if(!pad)return false;
        if(!g_connection_gate[port].blocked())return true;
        bool released=true;
        for(int b=SDL_CONTROLLER_BUTTON_A;b<=SDL_CONTROLLER_BUTTON_DPAD_RIGHT;++b)
            released=released && !SDL_GameControllerGetButton(pad,SDL_GameControllerButton(b));
        released=released && SDL_GameControllerGetAxis(pad,SDL_CONTROLLER_AXIS_TRIGGERLEFT)<=2000 &&
            SDL_GameControllerGetAxis(pad,SDL_CONTROLLER_AXIS_TRIGGERRIGHT)<=2000 &&
            at1_host_input::neutral(0,axis(pad,SDL_CONTROLLER_AXIS_LEFTX),axis(pad,SDL_CONTROLLER_AXIS_LEFTY),
                axis(pad,SDL_CONTROLLER_AXIS_RIGHTX),axis(pad,SDL_CONTROLLER_AXIS_RIGHTY));
        // Reconcile even missing release events before accepting the new owner.
        g_pad_buttons[port].reset();g_pad_triggers[port]=0;g_port_gate[port].reset_select();
        if (released && port == 0) g_stick_step = 0; // blocked menu events never saw the release
        return g_connection_gate[port].deliver(true,released,false);
    }();
    if (pad_ready) {
        std::uint16_t physical_buttons = 0;
        for (int b = SDL_CONTROLLER_BUTTON_A; b <= SDL_CONTROLLER_BUTTON_DPAD_RIGHT; ++b)
            if (SDL_GameControllerGetButton(pad, SDL_GameControllerButton(b)))
                physical_buttons |= at1_host_input::pad_mask(SDL_GameControllerButton(b));
        // Keep raw held buttons in the release-gate check as well: a blocked
        // button must not appear neutral just because its pulse was suppressed.
        pressed |= (physical_buttons | g_pad_buttons[port].sample(physical_buttons, ps2::frames_run(),
            game_allowed && !g_port_gate[port].blocked())) & ~kSelect;
        // Select, then Start opens the quick menu, and the game must get neither. So the game gets this Select late: once it has been
        // held for 300 ms without Start, or as a short press when it is let go without Start. (Start first and then Select would
        // already have reached the game: the way is Select first.) A Select of the keyboard (F3 by default) is not held back.
        const bool sel = (physical_buttons & kSelect) != 0, st = (physical_buttons & kStart) != 0;
        physical_select = sel;
        const bool select_delivered = g_port_gate[port].select(sel, st, SDL_GetTicks(), game_allowed);
        if (select_delivered) pressed |= kSelect;
        controller_buttons=std::uint16_t((physical_buttons&~kSelect)|(select_delivered?kSelect:0));
        if (sel && st) pressed &= ~kStart;
        const auto trigger = [&](SDL_GameControllerAxis a, std::uint16_t bit, std::uint8_t &pressure) {
            const int v = SDL_GameControllerGetAxis(pad, a);
            if (v <= 2000) return;
            controller_buttons |= bit;
            if (pressed & bit) return;
            pressed |= bit;
            pressure = static_cast<std::uint8_t>(std::max(1, v * 255 / 32767));
        };
        trigger(SDL_CONTROLLER_AXIS_TRIGGERLEFT, kL2, l2);
        trigger(SDL_CONTROLLER_AXIS_TRIGGERRIGHT, kR2, r2);
        if (lx == 0x80) lx = axis(pad, SDL_CONTROLLER_AXIS_LEFTX);
        if (ly == 0x80) ly = axis(pad, SDL_CONTROLLER_AXIS_LEFTY);
        if (rx == 0x80) rx = axis(pad, SDL_CONTROLLER_AXIS_RIGHTX);
        if (ry == 0x80) ry = axis(pad, SDL_CONTROLLER_AXIS_RIGHTY);
    }
    // Real devices do not control the game behind another application. The
    // explicit scripted-controller test retains its documented background mode.
    if (!g_port_gate[port].deliver(game_allowed, at1_host_input::neutral(pressed, lx, ly, rx, ry), physical_select)) {
        pressed = 0;
        lx = ly = rx = ry = 0x80;
        l2 = r2 = 0xFF;
    } else {
        rumble(port);  // while the game waits its rumble is not sent again, so it stops after 200 ms
    }
    static std::uint64_t last[2] = {~0ull, ~0ull};
    const std::uint64_t state = pressed | (static_cast<std::uint64_t>(rx) << 16) | (static_cast<std::uint64_t>(ry) << 24) | (static_cast<std::uint64_t>(lx) << 32) |
                                (static_cast<std::uint64_t>(ly) << 40) | (static_cast<std::uint64_t>(l2) << 48) | (static_cast<std::uint64_t>(r2) << 56);
    // Reconcile missed device events and the Select timer through the same
    // action producer. Keyboard and pointer own separate contributions.
    const bool admitted=game_allowed && !g_port_gate[port].blocked();
    if(pad_ready && admitted) {
        g_pad_triggers[port]=controller_buttons&(kL2|kR2);
        g_input_dispatcher.controller(unsigned(port),controller_buttons,SDL_GetTicks());
    } else {
        g_input_dispatcher.revoke(at1::input::Source::controller,unsigned(port),SDL_GetTicks());
    }
    if (state == last[port]) return;
    last[port] = state;
    if (g_pad_log) {
        static const char *const kNames[16] = {"select", "l3", "r3", "start", "up", "right", "down", "left",
                                               "l2", "r2", "l1", "r1", "triangle", "circle", "cross", "square"};
        std::string names;
        for (int i = 0; i < 16; ++i)
            if (pressed & (1u << i)) names += std::string(" ") + kNames[i];
        std::fprintf(stderr, "[pad] frame %llu port %d buttons %04X%s, left stick %u %u, right stick %u %u, l2 %u r2 %u\n",
                     static_cast<unsigned long long>(ps2::frames_run()), port + 1, pressed, names.empty() ? " none" : names.c_str(), lx, ly, rx, ry,
                     pressed & kL2 ? l2 : 0, pressed & kR2 ? r2 : 0);
    }
    ps2::set_pad_pressure(8, l2, port);
    ps2::set_pad_pressure(9, r2, port);
    // Button edges are delivered by drain_native_actions(), never overwritten
    // by this later aggregate snapshot.
    ps2::set_pad_axis(0, rx, port);
    ps2::set_pad_axis(1, ry, port);
    ps2::set_pad_axis(2, lx, port);
    ps2::set_pad_axis(3, ly, port);
}

#ifdef _WIN32
// One SDL event is handled through the last synchronous dispatch in this loop.
std::uint64_t input_qa_event{};
#endif
void drain_native_actions() {
    static const at1_host_input::InputDispatcher::Sinks sinks{
        native_menu_action,
        [](const desktop_input::PointerDispatch &command) {
            const bool accepted=!ps2::native_input_replaying() &&
                desktop_input::pointer_bridge().submit(command,ps2::frames_run());
#ifdef _WIN32
            if (input_qa_event && command.command.action==desktop_input::PointerAction::activate) {
                const auto &c=command.command;
                at1_input_response::add(at1_input_response::dispatch,{input_qa_event,c.frame,c.presented_frame,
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

// one event, took long (docs/hitches.md).
bool timed_poll_event(SDL_Event &e) {
    window_stage("asking the system for window events (SDL_PollEvent)");
    if (!ps2::hitch::on()) return SDL_PollEvent(&e) != 0;
    const auto t0 = ps2::hitch::Clock::now();
    const bool got = SDL_PollEvent(&e) != 0;
    const double ms = ps2::hitch::ms_since(t0);
    if (ms > ps2::hitch::threshold_ms() / 3)
        std::fprintf(stderr, "[hitch] SDL_PollEvent took %.1f ms (it returned %s, event type 0x%x)%s", ms, got ? "an event" : "nothing", got ? e.type : 0u, "\n");
    return got;
}

struct EventTimer {
    Uint32 type;
    ps2::hitch::Clock::time_point t0 = ps2::hitch::on() ? ps2::hitch::Clock::now() : ps2::hitch::Clock::time_point{};
    ~EventTimer() {
        if (!ps2::hitch::on()) return;
        const double ms = ps2::hitch::ms_since(t0);
        if (ms > ps2::hitch::threshold_ms() / 3) std::fprintf(stderr, "[hitch] handling the event of type 0x%x took %.1f ms%s", type, ms, "\n");
    }
};

void poll() {
    show_speed();
    window_stage("window thread: starting a pass of poll()");
    const bool focused=g_window && SDL_GetKeyboardFocus()==g_window;
    const bool lost_focus = g_desktop.focused() && !focused;
    g_desktop.set_focus(focused);
    if (lost_focus) suspend_gameplay(true);
    g_settings.tick(SDL_GetTicks(),g_desktop.focused(),set_player_video);
    service_system_settings();

    g_desktop.publish_environment(ps2::g_options.widescreen, !g_menu.is_open() && !g_port_gate[0].blocked());
    if (scripted_pads()) play_pad_script();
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
        struct ResetInputQaEvent { ~ResetInputQaEvent() {input_qa_event=0;} } reset_input_qa_event;
        if (input_dequeue && at1_input_response::includes(input_frame)) {
            input_qa_event=input_dequeue;
            at1_input_response::add(at1_input_response::mouse,{input_dequeue,input_frame,e.button.timestamp,
                std::uint32_t(e.button.x),std::uint32_t(e.button.y),unsigned(g_desktop.focused()),
                e.button.windowID,e.button.which});
        }
#endif
        if (e.type == SDL_WINDOWEVENT) {
            // Update focus and drawable once, before the cursor, controller
            // and menu handlers observe this window event.
            g_desktop.handle(e, !g_menu.is_open() && !g_port_gate[0].blocked(), ps2::g_options.widescreen, ps2::frames_run());
            if(e.window.event==SDL_WINDOWEVENT_FOCUS_LOST||e.window.event==SDL_WINDOWEVENT_MINIMIZED) {
                g_settings.tick(SDL_GetTicks(),false,set_player_video);
                suspend_gameplay(true);
            }
        }
        if (e.type == SDL_QUIT) {
            if (!admit_card_shutdown()) continue;
            ps2::halt("window closed");
            close_menu("the window was closed");  // a game that waits for the menu must go on to see the halt
        }
        const auto cursor_pad = controller_input(e) && !g_connection_gate[0].blocked() ? controller_id(g_pads[0]) : -1;
        g_cursor.event(e, SDL_GetWindowID(g_window), g_desktop.focused(), cursor_pad);
        controller_button_event(e, g_controls_capture<0 && !g_menu.is_open() && (g_desktop.focused() || scripted_pads()));
        const bool menu_owned = system_controls_event(e) || menu_event(e);
        drain_native_actions();
        if (menu_owned) {
            if (e.type != SDL_WINDOWEVENT) g_desktop.handle(e, false, ps2::g_options.widescreen, ps2::frames_run());
            drain_native_actions();
            continue;
        }
        g_desktop.validate_pointer_pulses(ps2::frames_run());
        if (e.type != SDL_WINDOWEVENT) g_desktop.handle(e, !g_menu.is_open() && !g_port_gate[0].blocked(), ps2::g_options.widescreen, ps2::frames_run());
        if (e.type == SDL_CONTROLLERAXISMOTION) {
            const auto pad_id = controller_id(g_pads[0]);
            const auto pad_family = g_pads[0] ? at1_host_input::family(SDL_GameControllerGetType(g_pads[0]),
                SDL_GetHintBoolean(SDL_HINT_GAMECONTROLLER_USE_BUTTON_LABELS, SDL_TRUE)) : ps2::at1_input_prompts::Device::unknown_pad;
            g_input_activity.motion(e, pad_id, pad_family, !g_menu.is_open() && !g_port_gate[0].blocked() &&
                !g_connection_gate[0].blocked() && (g_desktop.focused() || scripted_pads()));
        }
        drain_native_actions();
        if (keyboard_policy::host_keydown(e, SDL_GetWindowID(g_window), g_desktop.focused())) {
            const auto key = e.key.keysym.scancode;
            if (is_help_key(key))
                show_key_card((std::string("key ") + SDL_GetScancodeName(key) + " went down").c_str());
            handle_hotkey(key);
        }
        if (e.type == SDL_WINDOWEVENT && (e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED || e.window.event == SDL_WINDOWEVENT_EXPOSED) && g_overlay_on)
            menu_paint();  // the panel for the new size
        if (e.type == SDL_WINDOWEVENT && (e.window.event == SDL_WINDOWEVENT_FOCUS_GAINED || e.window.event == SDL_WINDOWEVENT_FOCUS_LOST)) {
            if (e.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) {
                g_focus_gained_ticks = SDL_GetTicks();
                sync_menu_stick();
                reload_keys_if_changed();
            }
            refresh_cursor();
        }

        if (e.type == SDL_AUDIODEVICEADDED || e.type == SDL_AUDIODEVICEREMOVED) audio_device_event(e.adevice);
        if (e.type == SDL_CONTROLLERDEVICEADDED) open_pad(e.cdevice.which);
        if (e.type == SDL_CONTROLLERDEVICEREMOVED && close_pad(e.cdevice.which)) open_available_pads();
        if (e.type == SDL_JOYDEVICEADDED && !SDL_IsGameController(e.jdevice.which))
            std::fprintf(stderr, "[pad] %s is not used: SDL knows no button layout for it (docs/sound-pad.md: gamecontrollerdb.txt)\n",
                         or_unknown(SDL_JoystickNameForIndex(e.jdevice.which)));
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
    window_stage("reading the controllers");
    const auto after_events = ps2::hitch::on() ? ps2::hitch::Clock::now() : ps2::hitch::Clock::time_point{};
    poll_port(0);
    poll_port(1);
    drain_native_actions();
    g_cursor.update(g_window);
    show_notice();
    if (ps2::hitch::on() && ps2::hitch::ms_since(after_events) > ps2::hitch::threshold_ms() / 3)
        std::fprintf(stderr, "[hitch] reading the controllers and the notice took %.1f ms%s", ps2::hitch::ms_since(after_events), "\n");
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
