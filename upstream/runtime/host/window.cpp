#include "window.hpp"
#include <ostream>
#include "at1_audio_trace.hpp"
#include "big_stack_thread.hpp"
#include "audio_output_device.hpp"

#include "ps2/system.hpp"

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <psapi.h>
#include <shellapi.h>
#include "wsl_code_prewarm.hpp"
#ifdef PS2_PROFILE
#include "profile.hpp"
#endif
#ifdef AT1_EMBEDDED_PLAYER
#include <shobjidl.h>
namespace port { void complete_embedded_window(int code) noexcept; }
#endif
#endif
#include <SDL.h>
#include <SDL_syswm.h>
#ifdef __APPLE__
#include <SDL_metal.h>
#include <mach/mach.h>
#endif
#ifndef _WIN32
#include <sys/resource.h>
#include <unistd.h>
#endif
#ifdef __linux__
#include <csignal>
#include <cerrno>
#include <cstring>
#include <sys/prctl.h>
#include <sys/syscall.h>
#ifdef __GLIBC__
#include <execinfo.h>
#endif
#endif

#include <algorithm>
#include <atomic>
#include <bit>
#include <charconv>
#include <chrono>
#include <exception>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "keymap.hpp"
#include "keyboard_policy.hpp"
#include "desktop_input.hpp"
#include "at1_host_input.hpp"
#include "controller_button_state.hpp"
#include "input_dispatcher.hpp"
#include "at1_cursor.hpp"
#include "presentation.hpp"
#include "ps2/at1_tail_trace.hpp"
#include "simulation_clock.hpp"
#include "simulation_wait.hpp"
#include "at1_scene_capture.hpp"
#include "ps2/native_pointer.hpp"
#include "native_snapshot.hpp"
#include "quickmenu.hpp"
#include "keymap_file.hpp"
#include "settings.hpp"
#include "at1_system_menu.hpp"
#include "at1_font_raster.hpp"
#include "at1_font_profiles.hpp"
#include "ps2/crash.hpp"
#include "ps2/hitch.hpp"
#include "ps2/at1_hitch_history.hpp"
#include "ps2/os.hpp"
#include "ps2/video.hpp"
#include "ps2/native_video.hpp"
#include "stretch.hpp"
#if defined(_WIN32) && defined(AT1_EMBEDDED_PLAYER) && defined(PS2_GPU)
#include "content_pack_selection.hpp"
#endif
#ifdef PS2_GPU
#include "../runtime/src/render/gpu/gpu.hpp"  // retained presentation/deadline owner
#include "../runtime/src/render/gpu/overlay.hpp"  // the quick menu's panel in the WebGPU present pass
#endif

namespace ps2::input_edge_trace {
bool includes(std::uint64_t frame);
}

namespace {

enum Button : std::uint16_t {
    kSelect = 1u << 0, kL3 = 1u << 1, kR3 = 1u << 2, kStart = 1u << 3,
    kUp = 1u << 4, kRight = 1u << 5, kDown = 1u << 6, kLeft = 1u << 7,
    kL2 = 1u << 8, kR2 = 1u << 9, kL1 = 1u << 10, kR1 = 1u << 11,
    kTriangle = 1u << 12, kCircle = 1u << 13, kCross = 1u << 14, kSquare = 1u << 15,
};

at1_host_input::Activity g_input_activity;
at1_host_input::InputDispatcher g_input_dispatcher(SDL_SCANCODE_SPACE);
void drain_native_actions();
void revoke_gameplay_actions() {
    g_input_dispatcher.revoke_gameplay();
    // Invalidate already transferred taps before a paused/menu frame can run.
    ps2::reset_native_input();
}
at1_host_input::PortGate g_port_gate[2];
// A new physical controller releases independently of the shared keyboard port.
at1_host_input::PortGate g_connection_gate[2];
at1_host_input::ControllerButtons g_pad_buttons[2];
std::uint16_t g_pad_triggers[2]{};
at1_host_input::Cursor g_cursor;

SDL_Window *g_window = nullptr;
#ifdef __APPLE__
SDL_MetalView g_metal_view = nullptr;
#endif
ps2sound::OutputDeviceRecovery g_audio;
void recover_audio_device();
void audio_device_event(const SDL_AudioDeviceEvent&);
ps2sound::SoundPipe *g_pipe = nullptr;  // the game's sound: pushed by the emulation thread, played (and stretched) by the device thread, host/stretch.hpp
// the keyboard drives the first controller port along with the first game controller, a second one is player 2
SDL_GameController *g_pads[2] = {};
// PS2_PAD_LOG=1 prints every change of what the two controller ports send to the game, and every rumble request
bool g_pad_log = false;
host_simulation::Clock g_simulation_clock;
bool g_gpu_present = false;
// Threaded native rendering ingests source pictures independently of presentation.
bool g_scheduled_gpu = false;

// Where the window thread is in its own loop ("asking the system for events", "drawing") and since when. Always on: two stores per
// step. The Linux watchdog prints it when no frame comes, so a window thread that is stuck in one call names the call (docs/linux.md,
// "The window freeze").
std::atomic<const char *> g_window_stage{nullptr};
std::atomic<std::int64_t> g_window_stage_since_ns{0};
void window_stage(const char *name) {
    g_window_stage_since_ns.store(ps2::hitch::now_ns(), std::memory_order_relaxed);
    g_window_stage.store(name, std::memory_order_release);
}

// --- keyboard and mouse (host/keymap.cpp, docs/keys.md) ---
//
// Which key works which button comes from keys.ini (written with the defaults on the first start, read again when the window
// gets the focus back after the file changed). The arrow keys are the D-pad only: they used to push the left stick as well, and
// a menu that reads both moved two entries for one press.
keymap::Config g_keys = keymap::defaults();
// Only the window thread owns capture and file writes. No debug-menu state.
bool g_system_controls=false,g_controls_wait_release=false;
unsigned g_controls_page=0;
int g_controls_capture=-1;
std::string g_controls_note;
bool write_key_lines(const std::vector<int>&);
bool system_controls_event(const SDL_Event&);

desktop_input::State g_desktop;
std::string g_keys_path;
keymap_file::Snapshot g_keys_disk;
bool g_keys_disk_known=false,g_keys_reload_needed=false;
std::string g_keys_save_error;
std::filesystem::file_time_type g_keys_time{};
// The picture look (F2): how the picture is enlarged and smoothed for the window (display only, the game and the saved pictures do not
// change). The choice sits in keys.ini ('look = ...'); PS2_LOOK=0..5 or a look word overrides it for a run and is not written.
int g_look = keymap::kDefaultLook;
bool g_look_forced = false;

// The title shows the speed; for a few seconds after F5, F8 or F9 a message is put in front of it.
std::string g_speed_title = "ps2-native-recomp";
std::string g_game_title;  // optional PS2_WINDOW_TITLE, supplied by the launcher
std::string g_notice_text;
std::string kStartNotice = "F1 = PC menu";  // the title for the first 30 s
Uint32 g_notice_until = 0;
// A short tone mixed into the game's sound says that a key worked, which the title cannot do in full screen. 0 none, else the kind of
// the message (1 saved, 2 loaded, 3 report written, 4 trouble). PS2_NO_BEEP=1 turns it off.
std::atomic<int> g_beep_request{0};
bool g_beep_on = true;

// The quick menu (F1, the extra menu key of keys.ini (none by default), hold Select then press Start or the Guide button on a controller;
// host/quickmenu.cpp). While it is open the
// emulation thread waits at the end of its frame (on_vblank), so the game stands still and makes no sound, and the window thread keeps
// drawing the last picture with the panel over it. The game's controller ports get nothing while it is open, and after it a port gets
// nothing until its buttons are all let go (the Enter or Cross that chose "Resume" must not reach the game).
quickmenu::Menu g_menu;
host_settings::Session g_settings;
host_settings::Video g_live_video;
int g_preview_seconds=-1;

std::atomic<bool> g_menu_hold{false};
std::string g_key_note;  // the keys page's message line: what the last change did
bool g_menu_redraw = false;  // show the picture again: the panel changed while the game sends none
quickmenu::Picture g_menu_picture;
Uint32 g_menu_opened_ticks = 0;
int g_stick_step[2] = {};  // the left stick moving the highlight: -1 up, 1 down, 0 near the middle

// The filter of upscaled 2D art (PS2_SHARP_2D: 0 soft, 1 sharp, 2 sharpest), the same way: this run's and keys.ini's for the next start.
int g_sharp_now = 1, g_sharp_next = 1;
bool g_sharp_locked = false;
// A short, nonmodal result for quick save/load, including in fullscreen.
std::string g_note_text;  // not empty while the note is up
Uint32 g_note_until = 0;
bool g_overlay_on = false;  // g_menu_picture is laid over the game's picture (the menu, or the note)
std::uint64_t g_script_extra = 0;  // the pad script's clock goes on while the menu is open (the game's frames stand still)

void refresh_title() {
    std::string title = g_speed_title;
    if (!g_notice_text.empty()) title = g_notice_text + "   |   " + title;
    if (!g_game_title.empty()) title = g_game_title + "   |   " + title;
    SDL_SetWindowTitle(g_window, title.c_str());
}

#ifdef __APPLE__
void destroy_metal_view() {
    if (!g_metal_view) return;
    SDL_Metal_DestroyView(g_metal_view);
    g_metal_view = nullptr;
}
#endif

bool attach_gpu() {

    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    if (!SDL_GetWindowWMInfo(g_window, &info)) {
        std::fprintf(stderr, "[window] WebGPU attach refused: SDL WMInfo: %s\n", SDL_GetError());
        return false;
    }
    ps2::WindowTarget target;
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(g_window, &w, &h);
    target.width = static_cast<std::uint32_t>(w);
    target.height = static_cast<std::uint32_t>(h);
    switch (info.subsystem) {
#if defined(__APPLE__) && defined(SDL_VIDEO_DRIVER_COCOA)
    case SDL_SYSWM_COCOA:
        g_metal_view = SDL_Metal_CreateView(g_window);
        if (!g_metal_view) return false;
        target.kind = ps2::WindowTarget::Metal;
        target.surface = SDL_Metal_GetLayer(g_metal_view);
        break;
#endif
#if defined(SDL_VIDEO_DRIVER_X11)
    case SDL_SYSWM_X11:
        target.kind = ps2::WindowTarget::X11;
        target.display = info.info.x11.display;
        target.window = static_cast<std::uint64_t>(info.info.x11.window);
        break;
#endif
#if defined(SDL_VIDEO_DRIVER_WAYLAND)
    case SDL_SYSWM_WAYLAND:
        target.kind = ps2::WindowTarget::Wayland;
        target.display = info.info.wl.display;
        target.surface = info.info.wl.surface;
        break;
#endif
#if defined(SDL_VIDEO_DRIVER_WINDOWS)
    case SDL_SYSWM_WINDOWS:
        target.kind = ps2::WindowTarget::Win32;
        target.display = info.info.win.hinstance;
        target.surface = info.info.win.window;
        break;
#endif
    default:
        std::fprintf(stderr, "[window] WebGPU attach refused: unsupported SDL subsystem=%d\n", int(info.subsystem));
        return false;
    }
    // attach_window initializes GS against this target before device/shaders.
    const bool attached = ps2::attach_window(target);
    if (!attached) std::fprintf(stderr, "[window] WebGPU attach refused downstream: kind=%d drawable=%dx%d\n", int(target.kind), w, h);
#ifdef __APPLE__
    if (!attached) destroy_metal_view();
#endif
    return attached;
}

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

void sync_menu_stick(int port) {
    const int value = g_pads[port] ? SDL_GameControllerGetAxis(g_pads[port], SDL_CONTROLLER_AXIS_LEFTY) : 0;
    g_stick_step[port] = menu_stick_direction(value);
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
            sync_menu_stick(port);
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
        g_stick_step[port] = 0;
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
        return static_cast<Sint16>(std::clamp(value * 2 - 32768, -32768, 32767));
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
        const SDL_JoystickID id = SDL_JoystickInstanceID(v.joystick);
        SDL_JoystickClose(v.joystick);
        v.joystick = nullptr;
        for (int i = 0; i < SDL_NumJoysticks(); ++i)
            if (SDL_JoystickGetDeviceInstanceID(i) == id) {
                SDL_JoystickDetachVirtual(i);
                break;
            }
        return;
    }
    static const char *const kNames[4] = {"ps2run virtual controller 0", "ps2run virtual controller 1", "ps2run virtual controller 2",
                                          "ps2run virtual controller 3"};
    SDL_VirtualJoystickDesc desc;
    SDL_zero(desc);
    desc.version = SDL_VIRTUAL_JOYSTICK_DESC_VERSION;
    desc.type = SDL_JOYSTICK_TYPE_GAMECONTROLLER;
    desc.naxes = SDL_CONTROLLER_AXIS_MAX;
    desc.nbuttons = SDL_CONTROLLER_BUTTON_DPAD_RIGHT + 1;
    desc.name = kNames[n];
    desc.userdata = reinterpret_cast<void *>(static_cast<std::intptr_t>(n));
    desc.Rumble = virtual_rumble;
    const int device = SDL_JoystickAttachVirtualEx(&desc);
    v.joystick = device >= 0 ? SDL_JoystickOpen(device) : nullptr;
    if (!v.joystick) {
        std::fprintf(stderr, "[pad] cannot attach virtual controller %d: %s\n", n, SDL_GetError());
        return;
    }
    SDL_JoystickSetVirtualAxis(v.joystick, SDL_CONTROLLER_AXIS_TRIGGERLEFT, SDL_JOYSTICK_AXIS_MIN);
    SDL_JoystickSetVirtualAxis(v.joystick, SDL_CONTROLLER_AXIS_TRIGGERRIGHT, SDL_JOYSTICK_AXIS_MIN);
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

// --- the key file and the key card ---

void refresh_cursor() {
    if(g_window)g_cursor.update(g_window);
}

void remember_keys_time() {
    std::error_code error;
    const auto t = std::filesystem::last_write_time(ps2::os::path(g_keys_path), error);
    if (!error) g_keys_time = t;
}

// Reads keys.ini completely; atomically creates defaults only when absent.
// I/O failure preserves current bindings. Invalid parsed lines are still logged.
void load_keys() {
    std::string text;
    bool have = false;
    try {
        const auto path=std::filesystem::absolute(std::filesystem::path(std::u8string(g_keys_path.begin(),g_keys_path.end())));
        auto snapshot=keymap_file::read(path);
        have=snapshot.exists;
        if(have)text=snapshot.bytes;
        else {
            const auto defaults=keymap::default_file_text();
            keymap_file::commit(path,snapshot,defaults);
            snapshot={true,defaults};
            std::fprintf(stderr,"[keys] created %s with the default keys\n",g_keys_path.c_str());
        }
        g_keys_disk=std::move(snapshot);g_keys_disk_known=true;g_keys_reload_needed=false;
    } catch(const std::exception &error) {
        // In particular, focus return must not replace working bindings after
        // a partial/failed read or overwrite an unreadable file with defaults.
        g_key_note="Keys reload failed; current bindings kept.";
        std::fprintf(stderr,"[keys] cannot load/create %s: %s; current bindings kept\n",g_keys_path.c_str(),error.what());
        return;
    }
    if(g_key_note=="Keys reload failed; current bindings kept.")g_key_note.clear();
    keymap::Config config = keymap::defaults();
    std::vector<std::string> problems;
    if (have) keymap::parse(text, config, problems);
    for (const std::string &p : problems) std::fprintf(stderr, "[keys] %s, %s\n", g_keys_path.c_str(), p.c_str());
    g_keys = config;
    kStartNotice = "Map [" + keymap::keys_text(g_keys, keymap::R2) + "]  Jump / Back ["
        + keymap::keys_text(g_keys, keymap::Cross) + "]  Confirm [" + keymap::keys_text(g_keys, keymap::Circle)
        + "]  Game menu [" + keymap::keys_text(g_keys, keymap::Triangle) + "]  PC menu [F1]";
    if (!g_look_forced && config.look >= 0) g_look = config.look;
    g_keys.look = g_look;
    ps2::set_video_options(static_cast<std::uint32_t>(g_look));
    remember_keys_time();
    std::fprintf(stderr, "[keys] %s: %s%zu problem%s\n", g_keys_path.c_str(), have ? "read, " : "defaults, ", problems.size(),
                 problems.size() == 1 ? "" : "s");
    refresh_cursor();
}

// when the window gets the focus back, and when the key card opens: pick up changes the player made to keys.ini
void reload_keys_if_changed() {
    if (g_keys_path.empty()) return;
    std::error_code error;
    const auto t = std::filesystem::last_write_time(ps2::os::path(g_keys_path), error);
    if (error || t != g_keys_time || g_keys_reload_needed) load_keys();  // missing: written again with the defaults
}

#ifdef _WIN32
void edit_keys_file() {
    const std::wstring path = ps2::os::path(g_keys_path).wstring();
    if (reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
        ShellExecuteW(nullptr, L"open", L"notepad.exe", (L"\"" + path + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
}
#endif

// F1 (or the help key, H by default): the key card. A message box of the system. The buttons are the quick save and the quick load,
// for laptops where F5 and F8 need the Fn key.
//
// Windows and macOS: the box blocks the window thread while it is open (Windows keeps answering the window's messages inside the box;
// the game holds: the picture stands, the sound goes quiet, and it goes on where it was when the box closes).
//
// Everywhere else (Linux, the BSDs): the box runs on a thread of its own and the game keeps running behind it. SDL's box there is a
// separate program (zenity) or a window of the compositor, and the window thread must never wait for it: a box that is hidden by the
// compositor, opened on another workspace, or simply not noticed stopped the whole game for as long as it stood (the window thread
// answers the compositor, draws the pictures and takes the emulation's frames; GTA III froze 14 s that way on 2026-10-29,
// docs/linux.md "The window freeze"). The answer is taken in poll(), on the window thread.
#if !defined(_WIN32) && !defined(__APPLE__)
#define PS2_KEY_CARD_ON_A_THREAD 1
#endif

enum KeyCardChoice { kCardClose, kCardSave, kCardLoad, kCardEdit };

struct KeyCard {
    std::string text;
    std::atomic<int> state{0};  // 0 no box, 1 the box is open (its thread is in SDL_ShowMessageBox), 2 closed, the answer waits in poll()
    std::atomic<int> chosen{kCardClose};
    std::atomic<bool> failed{false};
    ps2::hitch::Clock::time_point opened{};
};
// never destroyed: a box that is still open when the program ends must not meet a destroyed object
KeyCard &g_card = *new KeyCard;
Uint32 g_focus_gained_ticks = 0;  // when the window last got the keyboard focus, for the log line when the card opens

void close_menu_if_open(const char *why);
void request_quick(ps2::QuickKey key);

// what happens after the box: restore the cursor and handle the button that was chosen
void key_card_answer(int chosen) {
    refresh_cursor();
    if (chosen == kCardSave || chosen == kCardLoad) {
        close_menu_if_open("a button of the key card");  // the card was opened from the menu, which still holds the game
        request_quick(chosen == kCardSave ? ps2::QuickKey::save : ps2::QuickKey::load);
    }
#ifdef _WIN32
    else if (chosen == kCardEdit) edit_keys_file();
#endif
}

// the window thread, once per pass of poll(): the box on its thread has closed
void take_key_card_answer() {
#ifdef PS2_KEY_CARD_ON_A_THREAD
    if (g_card.state.load(std::memory_order_acquire) != 2) return;
    const double seconds = ps2::hitch::ms_since(g_card.opened) / 1000.0;
    if (!g_card.failed.load()) std::fprintf(stderr, "[keys] the key card was closed after %.1f s (the game ran on behind it)\n", seconds);
    const int chosen = g_card.chosen.load();
    g_card.state.store(0, std::memory_order_release);
    key_card_answer(chosen);
#endif
}

// why: the name of the key that opened it, for the log (how a card opens that nobody meant to open is the question this answers)
void show_key_card(const char *why) {
#ifdef PS2_KEY_CARD_ON_A_THREAD
    if (g_card.state.load(std::memory_order_acquire) != 0) return;  // one box at a time
#endif
    reload_keys_if_changed();
    g_card.text = keymap::card_text(g_keys);
    if (!g_keys_path.empty())
        g_card.text += "\nTo change keys: \"Change keys\" in the quick menu, or edit this file (the game reads it again when you come back):\n" + g_keys_path + "\n";
    if (g_notice_text == kStartNotice) {
        g_notice_text.clear();
        refresh_title();
    }
    const Uint32 since_focus = SDL_GetTicks() - g_focus_gained_ticks;
    std::fprintf(stderr, "[keys] the key card opens (%s; the window got the keyboard focus %s)\n", why,
                 g_focus_gained_ticks && since_focus < 3000 ? (std::to_string(since_focus) + " ms before").c_str() : "more than 3 s before or never");
    SDL_ShowCursor(SDL_ENABLE);
    g_card.opened = ps2::hitch::Clock::now();
#ifdef PS2_KEY_CARD_ON_A_THREAD
    g_card.failed.store(false);
    g_card.chosen.store(kCardClose);
    g_card.state.store(1, std::memory_order_release);
    std::thread([] {
        SDL_MessageBoxButtonData buttons[] = {
            {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, kCardClose, "Close"},
            {0, kCardSave, "Quick save (F5)"},
            {0, kCardLoad, "Quick load (F8)"},
        };
        SDL_MessageBoxData box{};
        box.flags = SDL_MESSAGEBOX_INFORMATION;
        box.window = nullptr;  // the box is not tied to the game window, whose thread is not the one that waits for it
        box.title = "Keys (F1)";
        box.message = g_card.text.c_str();
        box.numbuttons = static_cast<int>(std::size(buttons));
        box.buttons = buttons;
        int chosen = kCardClose;
        if (SDL_ShowMessageBox(&box, &chosen) != 0) {
            std::fprintf(stderr, "[keys] cannot show the key card: %s\n", SDL_GetError());
            g_card.failed.store(true);
            chosen = kCardClose;
        }
        g_card.chosen.store(chosen);
        g_card.state.store(2, std::memory_order_release);
    }).detach();
#else
    SDL_MessageBoxButtonData buttons[] = {
        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, kCardClose, "Close"},
        {0, kCardSave, "Quick save (F5)"},
        {0, kCardLoad, "Quick load (F8)"},
#ifdef _WIN32
        {0, kCardEdit, "Edit keys.ini"},
#endif
    };
    SDL_MessageBoxData box{};
    box.flags = SDL_MESSAGEBOX_INFORMATION;
    box.window = g_window;
    box.title = "Keys (F1)";
    box.message = g_card.text.c_str();
    box.numbuttons = static_cast<int>(std::size(buttons));
    box.buttons = buttons;
    int chosen = kCardClose;
    if (SDL_ShowMessageBox(&box, &chosen) != 0) {
        std::fprintf(stderr, "[keys] cannot show the key card: %s\n", SDL_GetError());
        chosen = kCardClose;
    }
    key_card_answer(chosen);
#endif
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
    const auto state = g_desktop.sample(ps2::frames_run());
    const auto any = [&](int action) {
        return desktop_input::action_down(g_keys, state, action);
    };
    const bool native_menu=desktop_input::keyboard_navigation().active(ps2::frames_run(),desktop_input::pointer_bridge().environment());
    g_input_dispatcher.set_menu_navigation(g_keys,native_menu,SDL_GetTicks());
    pressed |= native_menu ? at1_host_input::menu_keyboard_buttons(g_keys,state) : desktop_input::buttons(g_keys, state);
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
    const bool game_allowed = g_controls_capture<0 && !g_menu.is_open() && (g_desktop.focused() || !g_script.empty());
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
        if(released)g_stick_step[port]=0; // blocked menu events never saw the release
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
        const bool sel = SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_BACK), st = SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_START);
        physical_select = sel;
        const bool select_delivered = g_port_gate[port].select(sel, st, SDL_GetTicks(), game_allowed);
        if (select_delivered) pressed |= kSelect;
        controller_buttons=std::uint16_t((physical_buttons&~kSelect)|(select_delivered?kSelect:0));
        if (sel && st) pressed &= ~kStart;
        const auto trigger = [&](SDL_GameControllerAxis a, std::uint16_t bit, std::uint8_t &pressure) {
            const int v = SDL_GameControllerGetAxis(pad, a);
            if (v <= 2000 || (pressed & bit)) return;
            pressed |= bit;
            pressure = static_cast<std::uint8_t>(std::max(1, v * 255 / 32767));
        };
        trigger(SDL_CONTROLLER_AXIS_TRIGGERLEFT, kL2, l2);
        trigger(SDL_CONTROLLER_AXIS_TRIGGERRIGHT, kR2, r2);
        if(SDL_GameControllerGetAxis(pad,SDL_CONTROLLER_AXIS_TRIGGERLEFT)>2000) controller_buttons|=kL2;
        if(SDL_GameControllerGetAxis(pad,SDL_CONTROLLER_AXIS_TRIGGERRIGHT)>2000) controller_buttons|=kR2;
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
    } else if(!pad_ready || !admitted) {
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

// keys.ini with some lines changed (`change` maps the file's text to the new text, e.g. with keymap::with_look), the other lines as they are
bool rewrite_keys_file(const std::function<std::string(const std::string &)> &change, const char *what) {
    g_keys_save_error.clear();
    if (g_keys_path.empty()){g_keys_save_error="No keys.ini path.";return false;}
    try {
        keymap_file::require(g_keys_disk_known,"reload keys.ini before saving");
        const auto path=std::filesystem::absolute(std::filesystem::path(std::u8string(g_keys_path.begin(),g_keys_path.end())));
        const auto bytes=change(g_keys_disk.exists?g_keys_disk.bytes:keymap::default_file_text());
        keymap_file::commit(path,g_keys_disk,bytes);
        g_keys_disk={true,bytes};
        remember_keys_time();
        return true;
    } catch(const std::exception &error) {
        g_keys_save_error=error.what();
        if(g_keys_save_error.find("changed externally")!=std::string::npos){
            g_keys_reload_needed=true;
            g_keys_save_error="keys.ini changed; reopen PC menu to reload";
        }
        std::fprintf(stderr,"[keys] cannot save %s (%s): %s; changes are session-only\n",
                     g_keys_path.c_str(),what,error.what());
        return false;
    }
}

// F2: the next look (step -1: the one before, from the quick menu). The title says which one, and the choice goes into keys.ini (the
// other lines of the file stay as they are).
void cycle_look(int step = 1) {

    g_look = (g_look + step + keymap::kLookCount) % keymap::kLookCount;
    g_keys.look = g_look;
    ps2::set_video_options(static_cast<std::uint32_t>(g_look));
    g_notice_text = std::string("Picture look (F2): ") + keymap::look_name(g_look);
    g_notice_until = SDL_GetTicks() + 4000;
    refresh_title();
    std::fprintf(stderr, "[video] picture look %d: %s\n", g_look, keymap::look_name(g_look));
    if (g_look_forced) return;
    rewrite_keys_file([](const std::string &t) { return keymap::with_look(t, g_look); }, "look");
}

// --- the quick menu ---

// Window/render-owner transaction. This never changes the guest projection,
// source pixel chart, EE/SPU clocks, game RAM or pointer presentation ACKs.
bool set_player_video(const host_settings::Video &target,std::string &error) {
    if(!g_window){error="no game window";return false;}
    try{(void)at1_player_settings::video_patch(target);}catch(const std::exception &e){error=e.what();return false;}
    const auto before=g_live_video;
    host_presentation::source_edge.configure_motion(0); // drawable/settings transaction
    static bool window_state_uncertain=false;
    const bool client_change=target.width!=before.width||target.height!=before.height;
    if(!g_gpu_present && (target.render_percent!=before.render_percent||
                         target.present_mode!=before.present_mode||target.frame_latency!=before.frame_latency)) {
        error="Native renderer unavailable";
        return false;
    }
    const auto set_window=[&](const host_settings::Video &v,std::string &why) {
        const bool full=(SDL_GetWindowFlags(g_window)&SDL_WINDOW_FULLSCREEN)!=0;
        int observed_w=0,observed_h=0;
        if(!full)SDL_GetWindowSize(g_window,&observed_w,&observed_h);
        const bool resize=full?(client_change||window_state_uncertain):(observed_w!=v.width||observed_h!=v.height);
        if(full && (resize||!v.fullscreen))if(SDL_SetWindowFullscreen(g_window,0)!=0){why=SDL_GetError();return false;}
        if(resize || (full&&!v.fullscreen)) {
            SDL_SetWindowSize(g_window,v.width,v.height);
            int actual_w=0,actual_h=0;SDL_GetWindowSize(g_window,&actual_w,&actual_h);
            if(actual_w!=v.width||actual_h!=v.height){why="OS rejected requested window size";return false;}
        }
        if(v.fullscreen && !(SDL_GetWindowFlags(g_window)&SDL_WINDOW_FULLSCREEN))
            if(SDL_SetWindowFullscreen(g_window,SDL_WINDOW_FULLSCREEN_DESKTOP)!=0){why=SDL_GetError();return false;}
        if(bool(SDL_GetWindowFlags(g_window)&SDL_WINDOW_FULLSCREEN)!=v.fullscreen){why="OS rejected fullscreen mode";return false;}
        return true;
    };
    const auto set_drawable=[&]() -> const char * {
        if(!g_gpu_present)return nullptr;
        int width=0,height=0;
        SDL_GetWindowSizeInPixels(g_window,&width,&height);
        if(width<=0||height<=0)return "No drawable; restore window";
        return ps2::configure_window_video(static_cast<std::uint32_t>(width),static_cast<std::uint32_t>(height),
                                          target.render_percent,std::max(0,target.present_mode),std::max(0,target.frame_latency));
    };
    const auto restore_window=[&] {
        std::string restore_error;
        window_state_uncertain=!set_window(before,restore_error);
        if(window_state_uncertain)
            std::fprintf(stderr,"[settings] WARNING: window rollback failed: %s\n",restore_error.c_str());
    };
    if(!set_window(target,error)) {
        restore_window();
        return false;
    }
    if(const char *why=set_drawable()) {
        // GPU refusal is non-mutating, but SDL may already have resized. The
        // Session also verifies the previous target and latches failed recovery.
        error=why;
        restore_window();
        return false;
    }
    window_state_uncertain=false;
    host_presentation::boundary.configure(target.fps);
    host_presentation::set_interpolation_hz(target.interpolation_hz);
    g_cursor.set_scale(target.cursor);g_cursor.update(g_window);
    // Only request callback-owned changes after fallible window/GPU operations.
    // Preview cancellation/timeout uses this same setter and restores audio too.
    if(g_pipe&&target.audio_mode>=0)g_pipe->request_adaptive(target.audio_mode==0);
    if(g_pipe&&target.audio_background>=0)g_pipe->request_muted(target.audio_background==1&&!g_desktop.focused());
    // Store only the values consumed by this live transaction.
    g_live_video.width=target.width;g_live_video.height=target.height;g_live_video.fullscreen=target.fullscreen;
    g_live_video.fps=target.fps;g_live_video.cursor=target.cursor;
    g_live_video.interpolation_hz=target.interpolation_hz;
    g_live_video.render_percent=target.render_percent;g_live_video.present_mode=target.present_mode;
    g_live_video.frame_latency=target.frame_latency;
    if(target.audio_mode>=0)g_live_video.audio_mode=target.audio_mode;
    if(target.audio_background>=0)g_live_video.audio_background=target.audio_background;
    std::fprintf(stderr,"[settings] host window %dx%d fullscreen=%d present_cap=%d cursor=%d render_percent=%d present_mode=%d frame_latency=%d; EE/audio speed unchanged\n",
        target.width,target.height,int(target.fullscreen),target.fps,target.cursor,target.render_percent,target.present_mode,target.frame_latency);
    return true;
}
// The native System page owns settings requests. SDL/INI work stays on the
// host thread; the debug quickmenu never edits this transaction.
bool edit_player_setting(ps2::at1_system_menu::Command command, int step) {
    using ps2::at1_system_menu::Command;
    if(ps2::at1_system_menu::command_route(command)!=ps2::at1_system_menu::CommandRoute::player)return false;
    try {
        if (command == Command::cancel) return g_settings.cancel(set_player_video);
        if (command==Command::apply || command==Command::finish) {
            if (!g_settings.preview && !g_settings.recovery && g_settings.draft==g_settings.current) return true;
            if (!g_settings.apply(SDL_GetTicks(),set_player_video)) return false;
            return command==Command::apply || !g_settings.preview || g_settings.keep(set_player_video);
        }
        if (command == Command::begin) {
            if (g_settings.preview && !g_settings.cancel(set_player_video)) return false;
            g_settings.current.fullscreen = (SDL_GetWindowFlags(g_window) & SDL_WINDOW_FULLSCREEN) != 0;
            if (!g_settings.current.fullscreen)
                SDL_GetWindowSize(g_window, &g_settings.current.width, &g_settings.current.height);
            g_live_video.width=g_settings.current.width;g_live_video.height=g_settings.current.height;
            g_live_video.fullscreen=g_settings.current.fullscreen;
            g_settings.edit();
            return true;
        }
        if (g_settings.preview) {
            if(!g_settings.recovery)g_settings.note = "Keep or cancel the preview before editing.";
            return false;
        }
        if (!ps2::at1_system_menu::setting_enabled(command, g_settings.draft.fullscreen)) return false;
        if (command == Command::resolution) {
            SDL_DisplayMode mode{};
            const int display=g_window?SDL_GetWindowDisplayIndex(g_window):-1;
            const bool detected=display>=0&&SDL_GetDesktopDisplayMode(display,&mode)==0;
            std::vector<std::pair<int,int>> display_modes;
            const int count = display >= 0 ? SDL_GetNumDisplayModes(display) : 0;
            for (int index = 0; index < count; ++index) {
                SDL_DisplayMode supported{};
                if (SDL_GetDisplayMode(display, index, &supported) == 0)
                    display_modes.emplace_back(supported.w, supported.h);
            }
            const auto sizes=host_settings::sizes_for_display(detected?std::pair{mode.w,mode.h}:std::pair{0,0},
                                                            {g_settings.draft.width,g_settings.draft.height}, display_modes);
            const auto it = std::find(sizes.begin(), sizes.end(), std::pair{g_settings.draft.width,g_settings.draft.height});
            const int n = int(sizes.size()), index = it == sizes.end() ? (step < 0 ? 0 : n-1) : int(it-sizes.begin());
            const auto next = sizes[(index + (step < 0 ? -1 : 1) + n) % n];
            g_settings.draft.width = next.first; g_settings.draft.height = next.second;
        } else if (command == Command::fullscreen) g_settings.draft.fullscreen = !g_settings.draft.fullscreen;
        else if (command == Command::fps) {
            SDL_DisplayMode mode{};
            const int display=g_window?SDL_GetWindowDisplayIndex(g_window):-1;
            const int hz=display>=0&&SDL_GetCurrentDisplayMode(display,&mode)==0?mode.refresh_rate:0;
            const auto rates=host_presentation::rates_for_display(at1_player_settings::presentation_rates,hz,g_settings.draft.fps);
            g_settings.draft.fps=host_settings::cycle(g_settings.draft.fps,step,rates);
        }
        else if (command == Command::cursor) g_settings.draft.cursor = host_settings::cycle(g_settings.draft.cursor, step, {0,100,150,200});
        else if (command == Command::render_percent || command == Command::aspect) {
            if (g_settings.path.empty()) { g_settings.note = "Native video settings unavailable."; return false; }
            if(command==Command::aspect)g_settings.draft.widescreen=!g_settings.draft.widescreen;
            else host_settings::step_render(g_settings.draft,step);
        } else return false;
        g_settings.note.clear();
        return true;
    } catch (const std::exception &e) { g_settings.note = e.what(); return false; }
}

void load_pc_settings_text(const std::filesystem::path &settings_path) {
    try {
        const auto path = settings_path.parent_path() / "pc-settings.lang";
        at1_player_settings::no_reparse(path);
        if (!std::filesystem::is_regular_file(path)) return;
        std::ifstream file(path, std::ios::binary);
        std::string data(::at1::pc_settings_text::max_catalog_bytes + 1, '\0');
        file.read(data.data(), std::streamsize(data.size()));
        if (file.bad() || (!file && !file.eof())) return;
        data.resize(std::size_t(file.gcount()));
        auto catalog = ::at1::pc_settings_text::Catalog::parse(data, ::at1::pc_settings::text_fields);
        if (!catalog || catalog->empty()) return;
        ps2::at1_system_menu::host_set_pc_settings_text(std::move(*catalog), +[](char32_t c, ::at1::native_ui::Glyph &out) {
            quickmenu::Glyph bitmap;
            if (!quickmenu::bitmap_glyph(c, bitmap)) return false;
            out = {};
            out.alpha4 = bitmap.tile;
            out.advance = bitmap.advance;
            return true;
        });
    } catch (const std::exception &error) {
        std::fprintf(stderr, "[settings] PC text override unavailable: %s\n", error.what());
    }
}

std::string audio_output_label(const std::string&);
bool g_system_settings = false, g_system_advanced = false, g_system_audio = false, g_system_audio_levels = false, g_system_packs = false;
// Begin with the field actions players need to discover. Both drawing and
// capture use this same order while keys.ini keeps its controller action IDs.
constexpr std::array<keymap::Action, keymap::kChangeableCount> system_control_actions{
    keymap::R2, keymap::Cross, keymap::Circle, keymap::Triangle,
    keymap::LeftUp, keymap::LeftDown, keymap::LeftLeft, keymap::LeftRight,
    keymap::DpadUp, keymap::DpadDown, keymap::DpadLeft, keymap::DpadRight,
    keymap::RightUp, keymap::RightDown, keymap::RightLeft, keymap::RightRight,
    keymap::Square, keymap::L1, keymap::R1, keymap::L2,
    keymap::L3, keymap::R3, keymap::Start, keymap::Select,
};
constexpr unsigned system_control_rows = 4;
constexpr unsigned system_control_pages = system_control_actions.size() / system_control_rows;
static_assert(system_control_pages * system_control_rows == system_control_actions.size());

bool content_packs_available() {
#if defined(_WIN32) && defined(AT1_EMBEDDED_PLAYER) && defined(PS2_GPU)
    static const bool manifest_owns_packs = ps2::os::env("PS2_PLAYER_MANIFEST_OWNS_PACKS") == "1";
    return !manifest_owns_packs && !g_settings.path.empty();
#else
    return false;
#endif
}
#if defined(_WIN32) && defined(AT1_EMBEDDED_PLAYER) && defined(PS2_GPU)
template<class T> struct PickCom {
    T* ptr=nullptr;
    ~PickCom() { if(ptr)ptr->Release(); }
};
std::optional<std::filesystem::path> choose_pack(bool texture) {
    SDL_SysWMinfo info{};
    SDL_VERSION(&info.version);
    if(!SDL_GetWindowWMInfo(g_window,&info)||info.subsystem!=SDL_SYSWM_WINDOWS)
        throw std::runtime_error("no native owner window");
    // Windows supplies the picker. No second frontend/process, extra packaged
    // DLL, COM registration or dependence on the global linker flags.
    struct Library {
        HMODULE handle=LoadLibraryExW(L"ole32.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        ~Library(){if(handle)FreeLibrary(handle);}
    } dll;
    if(!dll.handle)throw std::runtime_error("cannot load Windows COM");
    const auto address=[&](const char* name){return GetProcAddress(dll.handle,name);};
    const auto co_initialize=std::bit_cast<decltype(&CoInitializeEx)>(address("CoInitializeEx"));
    const auto co_uninitialize=std::bit_cast<decltype(&CoUninitialize)>(address("CoUninitialize"));
    const auto co_create=std::bit_cast<decltype(&CoCreateInstance)>(address("CoCreateInstance"));
    const auto co_free=std::bit_cast<decltype(&CoTaskMemFree)>(address("CoTaskMemFree"));
    if(!co_initialize||!co_uninitialize||!co_create||!co_free)throw std::runtime_error("missing Windows COM entry point");
    struct Apartment { decltype(&CoUninitialize) close; ~Apartment(){close();} };
    if(FAILED(co_initialize(nullptr,COINIT_APARTMENTTHREADED|COINIT_DISABLE_OLE1DDE)))throw std::runtime_error("cannot initialize COM apartment");
    Apartment apartment{co_uninitialize};
    // IFileOpenDialog CLSID and IID from the Windows SDK. Inline identities
    // avoid the separately linked UUID library on MinGW and on MSVC.
    constexpr GUID file_open{0xDC1C5A9C,0xE88A,0x4DDE,{0xA5,0xA1,0x60,0xF8,0x2A,0x20,0xAE,0xF7}};
    constexpr GUID iid{0xD57C7288,0xD4AD,0x4768,{0xBE,0x02,0x9D,0x96,0x95,0x32,0xD9,0x60}};
    PickCom<IFileOpenDialog> dialog;
    if(FAILED(co_create(file_open,nullptr,CLSCTX_INPROC_SERVER,iid,reinterpret_cast<void**>(&dialog.ptr)))||!dialog.ptr)
        throw std::runtime_error("cannot create picker");
    FILEOPENDIALOGOPTIONS options{};
    if(FAILED(dialog.ptr->GetOptions(&options)) ||
       FAILED(dialog.ptr->SetOptions(options|FOS_FORCEFILESYSTEM|FOS_PATHMUSTEXIST|FOS_NOCHANGEDIR|FOS_DONTADDTORECENT|
                                    (texture?FOS_PICKFOLDERS:FOS_FILEMUSTEXIST))))
        throw std::runtime_error("cannot configure picker");
    if(!texture) {
        const COMDLG_FILTERSPEC types[]={{L"Music manifests (*.txt)",L"*.txt"},{L"All files",L"*.*"}};
        if(FAILED(dialog.ptr->SetFileTypes(2,types)))throw std::runtime_error("cannot select manifest filter");
    }
    if(FAILED(dialog.ptr->SetTitle(texture?L"Choose texture pack folder":L"Choose music pack manifest")))throw std::runtime_error("cannot set picker title");
    g_desktop.suppress();
    g_port_gate[0].suspend();g_port_gate[1].suspend();
    const auto hr=dialog.ptr->Show(info.info.win.window);
    if(hr==HRESULT_FROM_WIN32(ERROR_CANCELLED))return std::nullopt;
    PickCom<IShellItem> item;
    if(FAILED(hr)||FAILED(dialog.ptr->GetResult(&item.ptr))||!item.ptr)
        throw std::runtime_error("cannot read picker result");
    struct PickPath { decltype(&CoTaskMemFree) free; PWSTR value=nullptr; ~PickPath(){free(value);} } result{co_free};
    if(FAILED(item.ptr->GetDisplayName(SIGDN_FILESYSPATH,&result.value))||!result.value)
        throw std::runtime_error("no filesystem path selected");
    return std::filesystem::path(result.value);
}
#endif
bool edit_content_pack(ps2::at1_system_menu::Command command) {
#if defined(_WIN32) && defined(AT1_EMBEDDED_PLAYER) && defined(PS2_GPU)
    using Command=ps2::at1_system_menu::Command;
    const bool texture=command==Command::choose_textures||command==Command::clear_textures;
    const bool clear=command==Command::clear_textures||command==Command::clear_music;
    std::optional<std::filesystem::path> selected;
    if(!clear){
        try { selected=choose_pack(texture); }
        catch(const std::exception &e) {std::fprintf(stderr,"[settings] pack picker: %s\n",e.what());g_settings.note="Cannot open the file picker";return false;}
        if(!selected)return false; // cancel leaves draft and status untouched
    }
    std::string value;
    try { if(selected)value=host_content_pack::validate_pack_path(*selected,texture,g_settings.path); }
    catch(const std::exception &e) {std::fprintf(stderr,"[settings] rejected pack: %s\n",e.what());g_settings.note="Invalid or unsupported pack";return false;}
    auto &draft=g_settings.draft;
    if(texture) { draft.texture_pack=std::move(value); if(clear)draft.wall_textures=at1_player_settings::WallTextures::original; }
    else { draft.music_pack=std::move(value); if(clear)draft.soundtrack=at1_player_settings::Soundtrack::original; }
    g_settings.note.clear();
    return true;
#else
    (void)command;
    return false;
#endif
}
ps2::at1_system_menu::HostView system_settings_view() {
    ps2::at1_system_menu::HostView result;
    result.available = g_window && !g_menu.is_open();
    result.preview = g_settings.preview;
    result.recovery = g_settings.recovery;
    result.save_for_restart = g_system_settings && g_settings.restart_only();
    result.unchanged = !g_system_settings || g_settings.draft == g_settings.current;
    result.advanced = g_system_settings && g_system_advanced;result.audio=g_system_settings&&g_system_audio;result.audio_levels=result.audio&&g_system_audio_levels;
    result.widescreen = ps2::g_options.widescreen;
    result.packs=g_system_settings&&g_system_packs;result.packs_available=content_packs_available();
    const auto &video = g_system_settings ? g_settings.draft : g_settings.current;
    result.next_widescreen=video.widescreen;
    result.texture_pack_set=video.texture_pack&&!video.texture_pack->empty();
    result.music_pack_set=video.music_pack&&!video.music_pack->empty();
    result.texture_pack_pending=video.texture_pack!=g_settings.boot.texture_pack;
    result.music_pack_pending=video.music_pack!=g_settings.boot.music_pack;
    result.aspect_pending=video.widescreen!=g_settings.boot.widescreen;
    result.language_managed=video.language!=at1_player_settings::Language::unspecified && !g_settings.path.empty();
    result.next_russian=video.language==at1_player_settings::Language::russian_opening;
    // A resource manifest can select Russian independently of the stored
    // language preference. Read the launcher-owned runtime choice, not the
    // draft (which may change while this page is open).
    static const bool japanese = ps2::os::env("PS2_AT1_TEXT_PACKAGE").empty();
    result.japanese=japanese;
    result.language_pending=video.language!=g_settings.boot.language;
    result.russian_available=g_settings.russian_available;
    using WallTextures = at1_player_settings::WallTextures;
    result.walls_available = !result.texture_pack_set && g_settings.boot.wall_textures != WallTextures::unavailable && !g_settings.path.empty();
    result.next_installed_walls = video.wall_textures == WallTextures::installed;
    result.walls_pending = video.wall_textures != g_settings.boot.wall_textures;
    using Soundtrack = at1_player_settings::Soundtrack;
    result.soundtrack_available = !result.music_pack_set && g_settings.boot.soundtrack != Soundtrack::unavailable && !g_settings.path.empty();
    result.next_installed_soundtrack = video.soundtrack == Soundtrack::installed;
    result.soundtrack_pending = video.soundtrack != g_settings.boot.soundtrack;
    result.render_percent=video.render_percent;
    result.interpolation_hz=video.interpolation_hz;
    result.width=video.width; result.height=video.height; result.fullscreen=video.fullscreen;
    // Before applying a fullscreen draft there is no fullscreen drawable to
    // report. Auto is more honest than the windowed restore size or a guessed
    // conversion from desktop logical units to high-DPI pixels.
    if (g_system_settings && result.available && result.fullscreen && !result.advanced && !result.audio &&
        (SDL_GetWindowFlags(g_window) & SDL_WINDOW_FULLSCREEN))
        SDL_GetWindowSizeInPixels(g_window, &result.desktop_width, &result.desktop_height);
    result.fps=video.fps; result.cursor=video.cursor;result.audio_mode=video.audio_mode;result.audio_background=video.audio_background;result.audio_buffer=video.audio_buffer;
    result.audio_output_default=video.audio_device.empty();
    // Keep exact UTF-8 identity in settings; the source widget gets a numbered,
    // bounded ASCII preview. Enumerate only while displaying the Audio page.
    if(result.audio&&!result.advanced) {
        const auto label=audio_output_label(video.audio_device);
        std::snprintf(result.audio_output_name.data(),result.audio_output_name.size(),"%s",label.c_str());
    }
    result.present_mode=std::max(0,video.present_mode);result.frame_latency=std::max(0,video.frame_latency);
    // Keep the auto-revert deadline visible inside the original 30-glyph page,
    // not only in the debug overlay. Preserve errors (especially failed revert).
    if (g_settings.preview && (g_settings.note == "Preview: keep changes or cancel within 15 seconds." ||
                               g_settings.note == "Keep or cancel the preview before editing.")) {
        std::snprintf(result.note.data(), result.note.size(), "Revert in %d s: keep / cancel",
                      g_settings.remaining(SDL_GetTicks()));
        return result;
    }
    // The recovered guest text widget accepts ASCII. Do not feed UTF-8 error
    // paths through its CP932 decoder or falsely imply Cyrillic glyph support.
    for (std::size_t i=0; i+1<result.note.size() && i<g_settings.note.size(); ++i) {
        const auto ch=static_cast<unsigned char>(g_settings.note[i]);
        result.note[i]=ch>=32 && ch<127 ? char(ch) : '?';
    }
    result.controls=g_system_settings&&g_system_controls;
    result.controls_page=g_controls_page;result.key_capture=g_controls_capture>=0;
    if(result.controls) {
        constexpr const char* names[]{"Up","Down","Left","Right","LS Up","LS Down","LS Left","LS Right","RS Up","RS Down","RS Left","RS Right","Jump/Back","Talk/OK","Square","Game menu","L1","R1","L2","Area map","L3","R3","Start","Select"};
        static_assert(std::size(names)==keymap::kChangeableCount);
        for (unsigned i=0; i<system_control_rows; ++i) {
            const auto action = system_control_actions[g_controls_page * system_control_rows + i];
            auto text=keymap::keys_text(g_keys,action);
            for(auto &c:text)if(static_cast<unsigned char>(c)<32||static_cast<unsigned char>(c)>=127)c='?';
            std::snprintf(result.key_rows[i].data(),result.key_rows[i].size(),"%s: %.40s",names[action],text.c_str());
        }
        const auto note=result.key_capture&&g_controls_note.empty()?"Press a key; Esc cancels":g_controls_note.c_str();
        std::snprintf(result.note.data(),result.note.size(),"%s",note);
    }
    return result;
}
bool reset_system_settings() {
    if (g_system_settings && !g_settings.cancel(set_player_video)) return false;
    g_system_controls=false;g_controls_capture=-1;g_controls_note.clear();
    g_system_settings = false;g_system_advanced=false;g_system_audio=false;g_system_audio_levels=false;g_system_packs=false;
    ps2::at1_system_menu::host_reset();
    return true;
}
void request_quick(ps2::QuickKey key) {
    // A load may restore guest page bytes but cannot replay an old host request.
    if (key == ps2::QuickKey::load && !reset_system_settings()) return;
    ps2::quick_request(key);
}
bool select_audio_output(host_settings::Video&,int,std::string&);
void service_system_settings() {
    namespace page = ps2::at1_system_menu;
    page::HostRequest request;
    if (page::host_take(request)) {
        bool accepted = false;
        if (system_settings_view().available) {
            const bool control_command=page::command_route(request.command)==page::CommandRoute::controls;
            if(control_command) {
                if(g_system_settings&&!g_settings.preview&&!g_settings.recovery) {
                    if(request.command==page::Command::controls&&!g_system_controls&&g_system_advanced&&!g_system_audio) {
                        g_system_controls=true;g_controls_page=0;g_controls_note.clear();accepted=true;
                    } else if(g_system_controls&&g_controls_capture<0) {
                        if(request.command==page::Command::controls_back) {g_system_controls=false;g_controls_note.clear();accepted=true;}
                        else if (request.command==page::Command::key_page) {
                            const unsigned offset = request.step<0 ? system_control_pages-1 : 1;
                            g_controls_page = (g_controls_page + offset) % system_control_pages;
                            g_controls_note.clear();accepted=true;
                        }
                        else if(request.command==page::Command::key_edit&&request.step>=1&&unsigned(request.step)<=system_control_rows) {
                            g_controls_note.clear();
                            g_controls_capture = system_control_actions[g_controls_page * system_control_rows + request.step - 1];
                            g_controls_wait_release=true;g_desktop.suppress();
                            g_port_gate[0].suspend();g_port_gate[1].suspend();accepted=true;
                        } else if(request.command==page::Command::key_save) {
                            std::vector<int> actions;for(int i=0;i<keymap::kChangeableCount;++i)actions.push_back(i);
                            accepted=write_key_lines(actions);g_controls_note=accepted?"Binding saved":"Not saved: session only";
                        }
                    }
                }
                page::host_complete(request,system_settings_view(),accepted);
                return;
            }
            if(g_system_controls) {page::host_complete(request,system_settings_view(),false);return;}
            const bool pack_command=page::command_route(request.command)==page::CommandRoute::packs;
            if(pack_command) {
                if(g_system_settings&&content_packs_available()&&!g_settings.preview&&!g_settings.recovery) {
                    if(g_system_advanced&&g_system_audio&&request.command==page::Command::packs&&!g_system_packs) {
                        g_system_packs=true;g_settings.note.clear();accepted=true;
                    } else if(g_system_packs) {
                        if(request.command==page::Command::packs_back) {g_system_packs=false;g_settings.note.clear();accepted=true;}
                        else if(request.command!=page::Command::packs) accepted=edit_content_pack(request.command);
                    }
                }
                page::host_complete(request,system_settings_view(),accepted);
                return;
            }
            if(g_system_packs&&request.command!=page::Command::apply&&request.command!=page::Command::cancel&&
               request.command!=page::Command::finish&&request.command!=page::Command::wall_textures) {
                page::host_complete(request,system_settings_view(),false);return;
            }
            const bool page_request=page::navigation_command(request.command);
            const auto route=page::command_route(request.command);
            const bool advanced_field=route==page::CommandRoute::advanced;
            const bool audio_field=route==page::CommandRoute::audio;
            const bool language_field=route==page::CommandRoute::language;
            const bool walls_field=route==page::CommandRoute::walls;
            const bool soundtrack_field=route==page::CommandRoute::soundtrack;
            if((page_request||advanced_field||audio_field||language_field||walls_field||soundtrack_field)&&g_system_settings) {
                if(g_settings.preview){if(!g_settings.recovery)g_settings.note="Keep or cancel the preview before editing.";}
                else if(page_request) {
                    const auto target=page::command_descriptor(request.command)->target;
                    g_system_advanced=target.advanced;
                    g_system_audio=target.audio;
                    g_system_audio_levels=target.audio_levels;
                    accepted=true;g_settings.note.clear();
                } else if (soundtrack_field) {
                    using Soundtrack = at1_player_settings::Soundtrack;
                    auto &soundtrack = g_settings.draft.soundtrack;
                    if (!g_system_audio || g_system_advanced || !g_system_audio_levels) g_settings.note = "Open More audio settings.";
                    else if (g_settings.path.empty() || soundtrack == Soundtrack::unavailable)
                        g_settings.note = "Soundtrack pack unavailable";
                    else {
                        soundtrack = soundtrack == Soundtrack::original ? Soundtrack::installed : Soundtrack::original;
                        accepted = true;
                        g_settings.note.clear();
                    }
                } else if (walls_field) {
                    using WallTextures = at1_player_settings::WallTextures;
                    auto &walls = g_settings.draft.wall_textures;
                    if (!g_system_packs) g_settings.note = "Open Content packs first.";
                    else if (g_settings.path.empty() || walls == WallTextures::unavailable ||
                             (g_settings.draft.texture_pack && !g_settings.draft.texture_pack->empty()))
                        g_settings.note = "Wall textures unavailable";
                    else {
                        walls = walls == WallTextures::original ? WallTextures::installed : WallTextures::original;
                        accepted = true;
                        g_settings.note.clear();
                    }
                } else if(language_field) {
                    if(!(g_system_advanced&&g_system_audio))g_settings.note="Open game and display first.";
                    else if(g_settings.path.empty() || g_settings.draft.language==at1_player_settings::Language::unspecified)
                        g_settings.note="Language unavailable";
                    else if(!(accepted=host_settings::step_language(g_settings.draft,g_settings.russian_available)))
                        g_settings.note="Russian package unavailable";
                    else g_settings.note.clear();
                } else if(advanced_field&&(!g_system_advanced||g_system_audio))g_settings.note="Open Advanced display first.";
                else if(audio_field&&(!g_system_audio||g_system_advanced))g_settings.note="Open Audio settings first.";
                else {
                    // Homogeneous draft edits share one member/choice dispatch;
                    // device selection and transactions keep their own owners.
                    struct Adjustment {
                        page::Command command;
                        int host_settings::Video::*field;
                        std::span<const int> choices;
                        bool clamp_nonnegative=false;
                    };
                    static constexpr int modes[]{0,1,2,3,4},latencies[]{0,1,2,3,4,5,6,7,8},binary[]{0,1};
                    static const std::array adjustments{
                        Adjustment{page::Command::present_mode,&host_settings::Video::present_mode,modes,true},
                        Adjustment{page::Command::frame_latency,&host_settings::Video::frame_latency,latencies,true},
                        Adjustment{page::Command::interpolation_hz,&host_settings::Video::interpolation_hz,at1_player_settings::interpolation_rates},
                        Adjustment{page::Command::audio_mode,&host_settings::Video::audio_mode,binary},
                        Adjustment{page::Command::background_audio,&host_settings::Video::audio_background,binary},
                        Adjustment{page::Command::audio_buffer,&host_settings::Video::audio_buffer,at1_player_settings::audio_buffers},
                    };
                    const auto adjustment=std::find_if(adjustments.begin(),adjustments.end(),
                        [&](const auto &entry){return entry.command==request.command;});
                    if(adjustment!=adjustments.end()) {
                        auto &value=g_settings.draft.*adjustment->field;
                        value=host_settings::cycle(adjustment->clamp_nonnegative?std::max(0,value):value,request.step,adjustment->choices);
                        accepted=true;g_settings.note.clear();
                    }
                    if(request.command==page::Command::audio_output)accepted=select_audio_output(g_settings.draft,request.step,g_settings.note);
                }
            } else if ((request.command==page::Command::aspect||request.command==page::Command::render_percent) &&
                       !(g_system_advanced&&g_system_audio))g_settings.note="Open Display settings first.";
            else if (request.command == page::Command::begin || request.command == page::Command::cancel || g_system_settings) {
                accepted=edit_player_setting(request.command, request.step);
                if (request.command==page::Command::begin) {g_system_settings=accepted;g_system_advanced=false;g_system_audio=false;g_system_audio_levels=false;g_system_packs=false;}
                if (accepted && (request.command==page::Command::cancel || request.command==page::Command::finish)) {
                    g_system_settings=false;g_system_advanced=false;g_system_audio=false;g_system_audio_levels=false;g_system_packs=false;
                }
            }
        }
        page::host_complete(request, system_settings_view(), accepted);
        std::fprintf(stderr,"[system-settings] request=%llu command=%u accepted=%d preview=%d present_cap=%d\n",
            static_cast<unsigned long long>(request.id), unsigned(request.command), int(accepted), int(g_settings.preview), g_live_video.fps);
    }
    page::host_publish(system_settings_view());
}

void toggle_fullscreen() {
    if (!g_window) return;
    if (g_system_settings && !reset_system_settings()) return;
    if (g_settings.preview && !g_settings.cancel(set_player_video)) return;
    const bool fullscreen=(SDL_GetWindowFlags(g_window)&SDL_WINDOW_FULLSCREEN)!=0;
    int width=0,height=0;
    if(!fullscreen)SDL_GetWindowSize(g_window,&width,&height);
    g_live_video=host_settings::windowed_restore(g_live_video,fullscreen,width,height);
    g_settings.current.width=g_live_video.width;g_settings.current.height=g_live_video.height;
    auto target=g_live_video;target.fullscreen=!fullscreen;
    std::string error;
    if(set_player_video(target,error))g_settings.current.fullscreen=target.fullscreen;
    else std::fprintf(stderr,"[video] fullscreen change failed: %s\n",error.c_str());
}

void window_pixels(int &w, int &h) {
    w = h = 0;
    SDL_GetWindowSizeInPixels(g_window, &w, &h);
}

// Makes the panel (the menu, or the note after it) for the window's size and hands it to the one who draws (or takes it away).
void menu_paint(bool show_again = true) {
    if (show_again && !g_scheduled_gpu) g_menu_redraw = true; // scheduled overlay dirtiness retires with native completion
    g_overlay_on = g_menu.is_open() || !g_note_text.empty();
    if (!g_overlay_on) {
#ifdef PS2_GPU
        if (g_gpu_present) ps2::renderer::gpu::set_overlay(nullptr, 0, 0, 0, 0);
#endif
        return;
    }
    int w = 0, h = 0;
    window_pixels(w, h);
    if (g_menu.is_open()) {
        quickmenu::Values v;
        v.confirm_key=keyboard_policy::label(g_keys,keyboard_policy::Command::confirm);
        v.cancel_key=keyboard_policy::label(g_keys,keyboard_policy::Command::cancel);
        v.look = keymap::look_name(g_look);
        v.sharp_now = g_sharp_now;
        v.sharp_next = g_sharp_next;
        v.sharp_locked = g_sharp_locked;
        if (g_menu.on_keys_page()) {
            for (int a = 0; a < keymap::kChangeableCount; ++a) v.key_rows.push_back({keymap::action_label(a), keymap::keys_text(g_keys, a)});
            v.key_note = g_key_note;
        }
        g_menu.draw(w, h, v, g_menu_picture);
    } else {
        quickmenu::Menu::draw_note(w, h, g_note_text, g_menu_picture);
    }
    const quickmenu::Picture &p = g_menu_picture;
#ifdef PS2_GPU
    if (g_gpu_present) {
        if (!p.width || !p.height || p.rgba.empty()) {
            ps2::renderer::gpu::set_overlay(nullptr,0,0,0,0);
            return;
        }
        ps2::renderer::gpu::set_overlay(p.rgba.data(), static_cast<std::uint32_t>(p.width), static_cast<std::uint32_t>(p.height), static_cast<std::uint32_t>(p.x),
                                  static_cast<std::uint32_t>(p.y));
        return;
    }
#endif
}

// the last picture once more, with the panel as it is now: the game sends no new ones while it waits
void menu_show_again() {
#ifdef PS2_GPU
    if (g_gpu_present) {
        if (g_scheduled_gpu) return;
        g_menu_redraw = !ps2::renderer::gpu::present_overlay_change();
        return;
    }
#endif
    g_menu_redraw = false;
}

#ifdef PS2_GPU
struct WindowMotion {
    std::uint64_t before{}, after{};
    unsigned consumed{};
    host_presentation::Clock::time_point retry{};
};
WindowMotion g_window_motion;

struct MotionWork {
    ps2::renderer::gpu::ScheduledMotionSlot slot{};
    host_presentation::Clock::time_point wake{};
    bool owns_interval{};
    bool adaptive{};
};

MotionWork next_motion_work(host_presentation::Clock::time_point now) {
    namespace hp = host_presentation;
    const int hz = hp::source_edge.motion_hz();
    if (!hz) { g_window_motion = {}; return {}; }
    const auto pair = ps2::renderer::gpu::scheduled_motion_pair();
    const bool adaptive=pair.midpoint!=hp::Clock::time_point{};
    if (!pair.before || !pair.after ||
        hp::source_edge.motion_deadline(pair.before) != pair.before_deadline ||
        hp::source_edge.motion_deadline(pair.after) != pair.after_deadline ||
        now >= pair.after_deadline) return {};
    for (unsigned i=0;i<pair.held_deadlines.size();++i)
        if (pair.held_deadlines[i]!=hp::Clock::time_point{} &&
            hp::source_edge.motion_deadline(pair.before+i+1)!=pair.held_deadlines[i]) return {};
    auto &turn = g_window_motion;
    if (pair.before != turn.before || pair.after != turn.after) turn = {pair.before,pair.after};
    const auto window = adaptive ? (!turn.consumed && now<pair.midpoint_expires ?
        hp::MotionWindow{pair.midpoint,pair.midpoint_expires,1} : hp::MotionWindow{}) :
        hp::motion_window(hz,pair.before_deadline,pair.after_deadline,pair.shown,now,turn.consumed,pair.held_deadlines);
    if (!window.ordinal) return {{},{},true};
    const auto lead = adaptive ? hp::slow_motion_record_lead : hp::motion_record_lead;
    return {{pair.before, pair.after, window.deadline, window.expires, static_cast<unsigned>(hz), window.ordinal},
            std::max(window.deadline - lead, turn.retry), true, adaptive};
}
#endif

void service_gpu_presentation([[maybe_unused]] bool allow_repeat = true, [[maybe_unused]] ps2::tail_trace::WindowPresentTrace *trace = nullptr, [[maybe_unused]] bool pre = false) {
#ifdef PS2_GPU
    if (g_scheduled_gpu) {
        using ps2::tail_trace::WindowDecision;
        const auto begin = trace ? ps2::tail_trace::Clock::now() : ps2::tail_trace::Clock::time_point{};
        const auto observe = [&](WindowDecision result) {
            if (!trace) return;
            const auto marker = ps2::picture_frame();
            const auto deadline = ps2::tail_trace::includes(marker) ? host_presentation::boundary.deadline()
                                                                       : host_presentation::Clock::time_point{};
            trace->decision(marker,pre,result,allow_repeat,begin,deadline);
        };
        if (!g_window || (SDL_GetWindowFlags(g_window)&(SDL_WINDOW_MINIMIZED|SDL_WINDOW_HIDDEN))) {
            ps2::renderer::gpu::suspend_presentation(); // no ACK resurrection when restored
            observe(WindowDecision::hidden);
            return;
        }
        using ps2::renderer::gpu::PictureAdmission;
        const auto attempt = [&](bool repeat, const ps2::renderer::gpu::ScheduledMotionSlot *slot = nullptr) {
            const auto admission = ps2::renderer::gpu::present_scheduled_picture(repeat,g_menu_redraw,slot);
            switch (admission) {
            case PictureAdmission::no_work: observe(WindowDecision::no_work); break;
            case PictureAdmission::deferred: observe(WindowDecision::deferred); break;
            case PictureAdmission::pending: observe(WindowDecision::pending); break;
            case PictureAdmission::completed:
                g_menu_redraw = false;
                observe(WindowDecision::submitted);
                break;
            case PictureAdmission::rejected: observe(WindowDecision::rejected); break;
            }
            return admission;
        };
        if (!g_menu_redraw && ps2::renderer::gpu::prepare_scheduled_source_drawable()) {
            observe(WindowDecision::pending);
            return;
        }
        const bool available = ps2::renderer::gpu::scheduled_picture_available();
        if (available && (g_menu_redraw || ps2::renderer::gpu::scheduled_picture_needs_present())) {
            // A prepared original owns first refusal on its source clock.
            // Other pictures still wait for the ordinary surface cap.
            const auto original_due=host_presentation::source_edge.original_clocked()
                ? ps2::renderer::gpu::scheduled_source_deadline() : host_presentation::Clock::time_point{};
            const bool ready=original_due==host_presentation::Clock::time_point{}
                ? host_presentation::boundary.ready() : host_presentation::Clock::now() >= original_due;
            if (ready) attempt(false);
            else observe(WindowDecision::capped);
            return;
        }
        // A busy source queue suppresses idle repeats, not an already sealed
        // pose with a held successor. The GPU owner still checks both fences,
        // spare capacity and the endpoint deadline before doing any work.
        if (!g_menu_redraw && ((!pre && allow_repeat) || (!available && host_presentation::source_edge.motion_hz()))) {
            const auto now = host_presentation::Clock::now();
            const auto next_source = ps2::renderer::gpu::scheduled_source_deadline();
            if (next_source != host_presentation::Clock::time_point{} && now >= next_source) {
                observe(WindowDecision::deferred);
                return; // source is due but still owns an unresolved gate / handoff
            }
            const auto work = next_motion_work(now);
            if (pre && !work.adaptive) return; // pre-work turns are only for a sealed slow midpoint
            if (work.owns_interval) {
                if (work.slot.ordinal && now >= work.wake) {
                    const auto outcome = attempt(false,&work.slot); // never turn an expired/refused pose into a repeat
                    if (outcome == PictureAdmission::completed || outcome == PictureAdmission::rejected)
                        g_window_motion.consumed = work.slot.ordinal;
                    g_window_motion.retry = now + std::chrono::microseconds(250);
                } else observe(WindowDecision::no_work);
                return;
            }
            if (next_source != host_presentation::Clock::time_point{}) {
                observe(WindowDecision::no_work);
                return; // spare capacity remains with the waiting source, not an old repeat
            }
        }
        if (!available) observe(WindowDecision::unavailable);
        else if (!allow_repeat || !ps2::renderer::gpu::scheduled_repeat_due()) observe(WindowDecision::no_work);
        else if (!host_presentation::boundary.ready()) observe(WindowDecision::capped);
        else attempt(true);
    }
#endif
}

#ifdef PS2_GPU
// Give the finish worker an early nominal recording. A finished held-world
// draw can enter the spare GPU slot before its visual deadline. Mandatory
// sources and a due slow midpoint keep their existing presentation turns.
void service_midpoint_before_native(ps2::tail_trace::WindowPresentTrace *trace) {
    if (g_menu_redraw) return;
    const auto now=host_presentation::Clock::now();
    const auto work=next_motion_work(now);
    if (!work.slot.ordinal) return;
    if (work.adaptive) {
        if (now>=work.wake) service_gpu_presentation(false,trace,true);
    } else {
        ps2::renderer::gpu::prepare_nominal_motion(work.slot);
    }
}
#endif

bool capture_holds_source() {
#ifdef PS2_GPU
    return g_scheduled_gpu && ps2::renderer::gpu::capture_source_pending();
#else
    return false;
#endif
}

int presentation_wait_timeout() {
    if (!g_window || (SDL_GetWindowFlags(g_window)&(SDL_WINDOW_MINIMIZED|SDL_WINDOW_HIDDEN))) return 4;
#ifdef PS2_GPU
    if (g_scheduled_gpu) {
        namespace hp = host_presentation;
        const auto now = hp::Clock::now();
        const auto slice = [now](hp::Clock::time_point target) {
            if (target == hp::Clock::time_point{}) return 4;
            return int(std::clamp(std::chrono::duration_cast<std::chrono::milliseconds>(target - now).count(),
                                  std::chrono::milliseconds::rep{0}, std::chrono::milliseconds::rep{4}));
        };
        const auto available = ps2::renderer::gpu::scheduled_picture_available();
        if (available && (g_menu_redraw || ps2::renderer::gpu::scheduled_picture_needs_present())) {
            const auto original_due=hp::source_edge.original_clocked()
                ? ps2::renderer::gpu::scheduled_source_deadline() : hp::Clock::time_point{};
            return original_due==hp::Clock::time_point{} ? hp::boundary.wait_timeout_ms(4,now) : slice(original_due);
        }
        const auto motion = next_motion_work(now);
        const auto next_source = ps2::renderer::gpu::scheduled_source_deadline();
        const auto timeout = next_source > now ? slice(next_source) : 4;
        if (motion.owns_interval) return std::min(timeout,slice(motion.wake));
        if (next_source == hp::Clock::time_point{} && available && ps2::renderer::gpu::scheduled_repeat_due())
            return hp::boundary.wait_timeout_ms(timeout,now);
        return timeout;
    }
#endif
    return 4;
}

void open_menu(const char *why) {

    if (g_menu.is_open()) return;
    if (!reset_system_settings()) return;
    host_presentation::source_edge.configure_motion(0);
    reload_keys_if_changed();
    g_note_text.clear();
    g_key_note.clear();
    g_menu.open();
    sync_menu_stick(0); sync_menu_stick(1);
    g_desktop.suppress();
    revoke_gameplay_actions();
    for (auto &buttons : g_pad_buttons) buttons.suppress();
    g_port_gate[0].suspend();g_port_gate[1].suspend();
    g_menu.set_key_rows(keymap::kChangeableCount);
    g_menu_hold.store(true, std::memory_order_release);
    g_menu_opened_ticks = SDL_GetTicks();
    g_cursor.update(g_window);
    if (g_notice_text == kStartNotice) {
        g_notice_text.clear();
        refresh_title();
    }
    std::fprintf(stderr, "[menu] the quick menu opens (%s) at frame %llu; the game waits\n", why, static_cast<unsigned long long>(ps2::frames_run()));
    menu_paint();
}

void close_menu(const char *why) {
    if (!g_menu.is_open()) return;
    if(!g_settings.cancel(set_player_video)) { menu_paint(); return; }
    g_menu.close();
    g_desktop.suppress();
    revoke_gameplay_actions();
    for (auto &buttons : g_pad_buttons) buttons.suppress();
    g_port_gate[0].suspend();g_port_gate[1].suspend();
    menu_paint();  // takes the panel away (shown at once, before the game's next picture)
    refresh_cursor();
    std::fprintf(stderr, "[menu] the quick menu closes (%s) after %.1f s; the game goes on\n", why, (SDL_GetTicks() - g_menu_opened_ticks) / 1000.0);
    g_menu_hold.store(false, std::memory_order_release);
}

void close_menu_if_open(const char *why) { close_menu(why); }

void set_notice(const std::string &text) {
    g_notice_text = text;
    g_notice_until = SDL_GetTicks() + 5000;
    refresh_title();
}

// the lines of keys.ini for these buttons, written with the keys now in force (comments and every other line stay as they are)
bool write_key_lines(const std::vector<int> &actions) {
    if (actions.empty()) return true;
    return rewrite_keys_file(
        [&](const std::string &text) {
            return at1_host_input::edited_file_text(text, g_keys, actions);
        },
        "new keys");
}

// the key card's and the menu's idea of a mouse button
int mouse_input(Uint8 button) {
    switch (button) {
    case SDL_BUTTON_LEFT: return keymap::kMouseLeft;
    case SDL_BUTTON_MIDDLE: return keymap::kMouseMiddle;
    case SDL_BUTTON_RIGHT: return keymap::kMouseRight;
    case SDL_BUTTON_X1: return keymap::kMouseX1;
    case SDL_BUTTON_X2: return keymap::kMouseX2;
    default: return 0;
    }
}

// Native System capture consumes input before debug hotkeys/game dispatch.
bool system_controls_event(const SDL_Event &e) {
    if(g_controls_capture<0)return false;
    if(!g_system_controls||!g_system_settings||!g_desktop.focused()) {
        g_controls_capture=-1;g_controls_note="Binding cancelled";g_desktop.suppress();return false;
    }
    const bool input=desktop_input::desktop_event(e)||e.type==SDL_CONTROLLERBUTTONDOWN||
        e.type==SDL_CONTROLLERBUTTONUP||e.type==SDL_CONTROLLERAXISMOTION;
    if(!input)return false;
    if(e.type==SDL_CONTROLLERBUTTONDOWN||e.type==SDL_CONTROLLERBUTTONUP||e.type==SDL_CONTROLLERAXISMOTION) {
        const auto id=e.type==SDL_CONTROLLERAXISMOTION?e.caxis.which:e.cbutton.which;
        for(int port=0;port<2;++port)
            if(g_pads[port] && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(g_pads[port]))==id &&
               g_connection_gate[port].blocked())return true;
    }
    if(g_controls_wait_release)return true;
    if((e.type==SDL_KEYDOWN&&e.key.keysym.scancode==SDL_SCANCODE_ESCAPE)||e.type==SDL_CONTROLLERBUTTONDOWN) {
        g_controls_capture=-1;g_controls_note="Binding cancelled";
    } else {
        int key=0;
        if(e.type==SDL_KEYDOWN&&!e.key.repeat)key=e.key.keysym.scancode;
        else if(e.type==SDL_MOUSEBUTTONDOWN)key=mouse_input(e.button.button);
        else if(e.type==SDL_MOUSEWHEEL) {const int d=desktop_input::wheel_vertical(e.wheel);key=d>0?keymap::kWheelUp:d<0?keymap::kWheelDown:0;}
        if(!key)return true;
        std::vector<int> changed;std::string detail;
        if(!keymap::assign_input(g_keys,g_controls_capture,key,changed,detail)) {
            g_controls_note="Reserved key; try another";return true;
        }
        g_controls_capture=-1;
        g_controls_note=write_key_lines(changed)?"Binding saved":"Not saved: session only";
    }
    g_desktop.suppress();g_port_gate[0].suspend();g_port_gate[1].suspend();
    ps2::at1_system_menu::host_publish(system_settings_view());
    return true;
}

// The keys page waits for a key: the next key or mouse button (wheel too) is the highlighted button's new key. Esc or a controller button
// cancels. Always true for the events that belong to input (nothing reaches the game).
bool capture_event(const SDL_Event &e) {
    int input = 0;
    switch (e.type) {
    case SDL_KEYDOWN:
        if (e.key.repeat) return true;
        if (e.key.keysym.scancode == SDL_SCANCODE_ESCAPE) {
            g_menu.stop_capture();
            g_key_note = "Nothing changed.";
            menu_paint();
            return true;
        }
        input = e.key.keysym.scancode;
        break;
    case SDL_MOUSEBUTTONDOWN: input = mouse_input(e.button.button); break;
    case SDL_MOUSEWHEEL: {
        // Record the same semantic direction the game will consume later.
        // Raw y has the opposite meaning on SDL's flipped-scroll devices.
        const int direction=desktop_input::wheel_vertical(e.wheel);
        input=direction>0?keymap::kWheelUp:direction<0?keymap::kWheelDown:0;
        break;
    }
    case SDL_CONTROLLERBUTTONDOWN:
        g_menu.stop_capture();
        g_key_note = "Nothing changed.";
        menu_paint();
        return true;
    case SDL_KEYUP: case SDL_MOUSEBUTTONUP: case SDL_MOUSEMOTION: case SDL_CONTROLLERBUTTONUP: case SDL_CONTROLLERAXISMOTION: return true;
    default: return false;
    }
    if (input == 0) return true;
    std::vector<int> changed;
    std::string message;
    const int action = g_menu.key_row();
    if (!keymap::assign_input(g_keys, action, input, changed, message)) {
        g_key_note = message;  // (it stays waiting)
    } else {
        g_menu.stop_capture();
        g_key_note = message;
        if(!write_key_lines(changed))g_key_note="Not saved: session only. "+g_key_note;
        std::fprintf(stderr, "[menu] keys: %s\n", message.c_str());
    }
    menu_paint();
    return true;
}

// what an entry does; step is -1 or 1 for left and right (Enter and a click go forward)
void menu_command(quickmenu::Command c, int step) {
    using quickmenu::Command;
    switch (c) {
    case Command::none: menu_paint(); return;  // (Quit asked once: the entry shows the question)
    case Command::resume: close_menu("Resume"); return;
    case Command::save:
        close_menu("Quick save");
        request_quick(ps2::QuickKey::save);
        return;
    case Command::load:
        close_menu("Quick load");
        request_quick(ps2::QuickKey::load);
        return;
    case Command::look: cycle_look(step); break;
    case Command::sharp_2d:
        if (g_sharp_locked) {
            set_notice("Text and menus are set by PS2_SHARP_2D; remove it to choose here");
            break;
        }
        g_sharp_next = (g_sharp_next + step + 3) % 3;
        g_keys.sharp_2d = g_sharp_next;
        rewrite_keys_file([](const std::string &t) { return keymap::with_sharp_2d(t, g_sharp_next); }, "2D art filter");
        set_notice(std::string("Text and menus: ") + keymap::sharp_2d_word(g_sharp_next) + (g_sharp_next == g_sharp_now ? "" : ", used when the game starts the next time"));
        std::fprintf(stderr, "[menu] 2D art %s for the next start (this run: %s)\n", keymap::sharp_2d_word(g_sharp_next), keymap::sharp_2d_word(g_sharp_now));
        break;
    case Command::change_keys: g_key_note.clear(); break;  // (the menu has switched to its keys page)
    case Command::key_edit: g_key_note.clear(); break;     // (the highlighted line waits for a key now)
    case Command::key_save: {
        std::vector<int> actions;
        for(int action=0;action<keymap::kChangeableCount;++action)actions.push_back(action);
        if(write_key_lines(actions))g_key_note="Displayed bindings saved.";
        else g_key_note="Not saved: "+g_keys_save_error+". Session only.";
        break;
    }
    case Command::key_defaults: {
        std::vector<int> changed;
        keymap::restore_default_inputs(g_keys, changed);
        const bool saved=write_key_lines(changed);
        g_key_note = changed.empty() ? "These are the default keys already." : "The default keys are back.";
        if(!saved)g_key_note="Not saved: session only. "+g_key_note;
        std::fprintf(stderr, "[menu] the default keys are back (%zu button%s changed)\n", changed.size(), changed.size() == 1 ? "" : "s");
        break;
    }
    case Command::keys:
        // the menu stays open behind the card (the game keeps holding); the card's own buttons close it when they save or load
        show_key_card("Keys in the quick menu");
        break;
    case Command::quit:
        std::fprintf(stderr, "[menu] Quit the game: the memory card is written, the game ends\n");
        ps2::flush_memory_card();  // right away, as when the window is closed
        ps2::halt("quit from the quick menu");
        close_menu("Quit the game");  // a game that waits for the menu must go on to see the halt
        return;
    }
    menu_paint();
}

bool is_help_key(SDL_Scancode k) {
    const std::vector<int> &keys = g_keys.inputs[keymap::Help];
    return std::find(keys.begin(), keys.end(), static_cast<int>(k)) != keys.end();
}

bool is_menu_key(SDL_Scancode k) {
    const std::vector<int> &keys = g_keys.inputs[keymap::Menu];
    return k == SDL_SCANCODE_F1 || std::find(keys.begin(), keys.end(), static_cast<int>(k)) != keys.end();
}

// Event-owned position in window pixels, including SDL logical-size conversion.
bool menu_pointer_select(const SDL_Event &e) {
    int x = 0, y = 0, ww = 1, wh = 1, pw = 0, ph = 0;
    if (!desktop_input::mouse_event_position(e,g_window,x,y)) return false;
    SDL_GetWindowSize(g_window, &ww, &wh);
    window_pixels(pw, ph);
    return g_menu.select_at(x * pw / std::max(ww, 1), y * ph / std::max(wh, 1));
}

// One semantic consumer for PC navigation, regardless of its physical device.
void native_menu_action(const at1_host_input::RoutedAction &action) {
    using A=at1::input::Action;
    if(action.event.edge!=at1::input::Edge::press)return;
    if(action.event.action==A::menu) {
        if(g_menu.is_open())close_menu("native menu action");
        else open_menu("native menu action");
        return;
    }
    if(!g_menu.is_open())return;
    switch(action.event.action) {
    case A::up:g_menu.move(-1);menu_paint();break;
    case A::down:g_menu.move(1);menu_paint();break;
    case A::left:menu_command(g_menu.side(),-1);break;
    case A::right:menu_command(g_menu.side(),1);break;
    case A::confirm:if(!action.repeat)menu_command(g_menu.choose(),1);break;
    case A::cancel:
        if(action.repeat)break;
        if(g_menu.back())menu_paint();else close_menu("native cancel action");
        break;
    case A::help:if(!action.repeat)menu_command(quickmenu::Command::keys,1);break;
    default:break;
    }
}

void drain_native_actions() {
    g_input_dispatcher.dispatch({
        native_menu_action,
        [](const desktop_input::PointerDispatch &command) {
            return !ps2::native_input_replaying() &&
                desktop_input::pointer_bridge().submit(command,ps2::frames_run());
        },
        [](at1::input::Source source,unsigned port) { ps2::revoke_native_input(source,port); },
        [](const at1::input::Event &event) { ps2::submit_native_input(event); },
        [](at1::input::Source source,unsigned) {
            if(source==at1::input::Source::controller) {
                if(g_pads[0])ps2::at1_input_prompts::accepted_input(at1_host_input::family(
                    SDL_GameControllerGetType(g_pads[0]),SDL_GetHintBoolean(SDL_HINT_GAMECONTROLLER_USE_BUTTON_LABELS,SDL_TRUE)));
            } else if(source==at1::input::Source::desktop || source==at1::input::Source::pointer || source==at1::input::Source::navigation) {
                ps2::at1_input_prompts::accepted_input(ps2::at1_input_prompts::Device::keyboard_mouse);
            }
        }
    });
}

// Keys, buttons and the mouse for the menu. True when the event was the menu's (while it is open every key and button is).
bool menu_event(const SDL_Event &e) {
    using quickmenu::Command;
    using A=at1::input::Action;
    using E=at1::input::Edge;
    const auto source=(e.type==SDL_CONTROLLERBUTTONDOWN||e.type==SDL_CONTROLLERBUTTONUP||e.type==SDL_CONTROLLERAXISMOTION)
        ? at1::input::Source::controller : at1::input::Source::desktop;
    const auto queue=[&](A action,E edge=E::press,bool repeat=false) {
        g_input_dispatcher.menu(action,edge,e.common.timestamp,repeat,source);
    };
    if(desktop_input::desktop_event(e) && !g_desktop.owns(e))return false;
    const bool input=e.type==SDL_KEYDOWN||e.type==SDL_KEYUP||e.type==SDL_MOUSEMOTION||e.type==SDL_MOUSEBUTTONDOWN||e.type==SDL_MOUSEBUTTONUP||e.type==SDL_MOUSEWHEEL||e.type==SDL_CONTROLLERBUTTONDOWN||e.type==SDL_CONTROLLERBUTTONUP||e.type==SDL_CONTROLLERAXISMOTION;
    if(input&&!g_desktop.focused())return g_menu.is_open();
    if(e.type==SDL_CONTROLLERBUTTONDOWN||e.type==SDL_CONTROLLERBUTTONUP||e.type==SDL_CONTROLLERAXISMOTION) {
        const auto id=e.type==SDL_CONTROLLERAXISMOTION?e.caxis.which:e.cbutton.which;
        const bool owned=(g_pads[0]&&SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(g_pads[0]))==id);
        if(!owned || g_connection_gate[0].blocked())return g_menu.is_open();
    }
    if (!g_menu.is_open()) {
        if (e.type == SDL_KEYDOWN && !e.key.repeat && is_menu_key(e.key.keysym.scancode)) {
            queue(A::menu);
            return true;
        }
        if (e.type == SDL_CONTROLLERBUTTONDOWN) {
            const int b = e.cbutton.button;
            const bool both = (b == SDL_CONTROLLER_BUTTON_START || b == SDL_CONTROLLER_BUTTON_BACK) &&
                (g_pad_buttons[0].held() & (kSelect | kStart)) == (kSelect | kStart);
            if (b == SDL_CONTROLLER_BUTTON_GUIDE || both) {
                if (both) {
                    // Own the complete chord even if settings recovery
                    // refuses to open the menu; retained Start is not gameplay.
                    g_pad_buttons[0].suppress();
                    g_port_gate[0].suspend();
                    g_input_dispatcher.revoke(at1::input::Source::controller,0);
                    ps2::revoke_native_input(at1::input::Source::controller,0);
                }
                queue(A::menu);
                return true;
            }
        }
        return false;
    }
    const auto side = [&](int step) { queue(step<0?A::left:A::right); };
    const auto move = [&](int step) { queue(step<0?A::up:A::down); };
    const auto back = [&](const char *) { queue(A::cancel); };
    if (g_menu.capturing()) return capture_event(e);
    switch (e.type) {
    case SDL_KEYDOWN: {
        const SDL_Scancode k = e.key.keysym.scancode;
        if (!e.key.repeat && is_menu_key(k)) {
            queue(A::menu);
            return true;
        }
        using K=keyboard_policy::Command;
        switch(keyboard_policy::command(g_keys,k,e.key.repeat!=0)) {
        case K::up:move(-1);return true;
        case K::down:move(1);return true;
        case K::left:side(-1);return true;
        case K::right:side(1);return true;
        case K::confirm:queue(A::confirm);return true;
        case K::cancel:back("bound keyboard cancel");return true;
        case K::none:break;
        }
        switch(k) {
        // the program's keys keep working; those that need the game running close the menu first
        case SDL_SCANCODE_F2: if (!e.key.repeat) menu_command(Command::look, 1); break;
        case SDL_SCANCODE_F5: if (!e.key.repeat) menu_command(Command::save, 1); break;
        case SDL_SCANCODE_F8: if (!e.key.repeat) menu_command(Command::load, 1); break;
        case SDL_SCANCODE_F9:
            if (!e.key.repeat) {
                close_menu("F9");
                request_quick(ps2::QuickKey::report);
            }
            break;
        case SDL_SCANCODE_F11: if (!e.key.repeat) { toggle_fullscreen(); menu_paint(); } break;
        default:
            if (!e.key.repeat && is_help_key(k)) queue(A::help);
            break;
        }
        return true;
    }
    case SDL_KEYUP: {
        using K=keyboard_policy::Command;
        switch(keyboard_policy::command(g_keys,e.key.keysym.scancode,false)) {
        case K::up:queue(A::up,E::release);break;
        case K::down:queue(A::down,E::release);break;
        case K::left:queue(A::left,E::release);break;
        case K::right:queue(A::right,E::release);break;
        case K::confirm:queue(A::confirm,E::release);break;
        case K::cancel:queue(A::cancel,E::release);break;
        case K::none:break;
        }
        return true;
    }
    case SDL_CONTROLLERBUTTONDOWN:
        switch (e.cbutton.button) {
        case SDL_CONTROLLER_BUTTON_DPAD_UP: move(-1); break;
        case SDL_CONTROLLER_BUTTON_DPAD_DOWN: move(1); break;
        case SDL_CONTROLLER_BUTTON_DPAD_LEFT: side(-1); break;
        case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: side(1); break;
        case SDL_CONTROLLER_BUTTON_A: queue(A::confirm); break;  // Cross (the bottom button)
        case SDL_CONTROLLER_BUTTON_B: back("Circle"); break;              // Circle (the right one)
        case SDL_CONTROLLER_BUTTON_GUIDE: queue(A::menu); break;
        case SDL_CONTROLLER_BUTTON_START: queue(A::menu); break;
        default: break;
        }
        return true;
    case SDL_CONTROLLERBUTTONUP:
        switch(e.cbutton.button) {
        case SDL_CONTROLLER_BUTTON_DPAD_UP:queue(A::up,E::release);break;
        case SDL_CONTROLLER_BUTTON_DPAD_DOWN:queue(A::down,E::release);break;
        case SDL_CONTROLLER_BUTTON_DPAD_LEFT:queue(A::left,E::release);break;
        case SDL_CONTROLLER_BUTTON_DPAD_RIGHT:queue(A::right,E::release);break;
        case SDL_CONTROLLER_BUTTON_A:queue(A::confirm,E::release);break;
        case SDL_CONTROLLER_BUTTON_B:queue(A::cancel,E::release);break;
        case SDL_CONTROLLER_BUTTON_START:case SDL_CONTROLLER_BUTTON_GUIDE:queue(A::menu,E::release);break;
        default:break;
        }
        return true;
    case SDL_CONTROLLERAXISMOTION:
        if (e.caxis.axis == SDL_CONTROLLER_AXIS_LEFTY) {
            // the left stick moves the highlight once per push
            int &was = g_stick_step[g_pads[1] && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(g_pads[1])) == e.caxis.which ? 1 : 0];
            if (const int step = step_menu_stick(e.caxis.value, was)) move(step);
        }
        return true;
    case SDL_MOUSEMOTION:
        if ((e.motion.xrel || e.motion.yrel) && menu_pointer_select(e)) menu_paint();  // only a pointer that moved (not one that the window moved under)
        return true;
    case SDL_MOUSEBUTTONDOWN:
        if (e.button.button == SDL_BUTTON_LEFT && menu_pointer_select(e)) queue(A::confirm);
        else if (e.button.button == SDL_BUTTON_RIGHT) back("the right mouse button");
        return true;
    case SDL_MOUSEBUTTONUP:
        if(e.button.button==SDL_BUTTON_LEFT)queue(A::confirm,E::release);
        else if(e.button.button==SDL_BUTTON_RIGHT)queue(A::cancel,E::release);
        return true;
    case SDL_MOUSEWHEEL:
        if (const int direction=desktop_input::wheel_vertical(e.wheel)) move(-direction);
        return true;
    default: return false;
    }
}

void show_notice() {
    ps2::QuickNotice n;
    if (ps2::quick_notice(n)) {
        g_notice_text = quickmenu::player_text(n.text, n.russian_text);
        g_notice_until = SDL_GetTicks() + (n.kind == 0 ? 5000u : 6000u);
        // Fullscreen has no title bar. Show a short, nonmodal confirmation
        // for either the menu or the hotkey, without covering an open menu.
        if (n.show_on_picture() && !g_menu.is_open()) {
            g_note_text = g_notice_text;
            g_note_until = SDL_GetTicks() + 2500;
            menu_paint(false);
        }
        if (g_beep_on && n.kind > 0) g_beep_request = n.kind;
        refresh_title();
    } else if (!g_notice_text.empty() && static_cast<Sint32>(SDL_GetTicks() - g_notice_until) >= 0) {
        g_notice_text.clear();
        refresh_title();
    }
    if (!g_note_text.empty() && static_cast<Sint32>(SDL_GetTicks() - g_note_until) >= 0) {
        g_note_text.clear();
        if (!g_menu.is_open()) menu_paint(false);
    }
}

// PS2_HITCH_LOG=<ms>: SDL_PollEvent also pumps the system's messages and looks for controllers; say when it, or the handling of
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

void queue_qa_map_key() {
    static const auto target=[] {
        const auto *setting=std::getenv("AT1_INPUT_MAP_KEY_FRAME_QA");
        if (!setting) return std::uint32_t{};
        const std::string_view number(setting);
        std::uint32_t frame{};
        const auto last=number.data()+number.size();
        const auto [end,error]=std::from_chars(number.data(),last,frame);
        return error==std::errc{} && end==last ? frame : 0u;
    }();
    if (!target || !g_window) return;
    static bool attempted{}, release_pending{};
    if (attempted && !release_pending) return;
    const auto marker=ps2::picture_frame();
    if (!attempted && marker<target) return;
    const auto post=[&](bool down) {
        SDL_Event event{};
        event.type=down ? SDL_KEYDOWN : SDL_KEYUP;
        event.key.windowID=SDL_GetWindowID(g_window);
        event.key.state=down ? SDL_PRESSED : SDL_RELEASED;
        event.key.keysym.scancode=SDL_SCANCODE_M;
        event.key.keysym.sym=SDLK_m;
        const auto before=ps2::tail_trace::Clock::now();
        const bool queued=SDL_PushEvent(&event)==1;
        const auto after=ps2::tail_trace::Clock::now();
        if (ps2::input_edge_trace::includes(marker))
            ps2::tail_trace::event("input-qa-enqueue",marker,target,unsigned(down)*2+unsigned(queued),before,after);
        return queued;
    };
    if (!attempted) {
        attempted=true;
        if (marker!=target || !g_desktop.focused() || g_menu.is_open() ||
            g_controls_capture>=0 || g_port_gate[0].blocked()) return;
        release_pending=post(true);
    }
    if (release_pending) release_pending=!post(false);
}

void show_speed();

void poll() {
    show_speed();
    window_stage("window thread: starting a pass of poll()");
    at1_host_input::publish(g_keys);
    g_desktop.set_resize_sink([](int width,int height) {
        if(g_gpu_present)ps2::resize_window(static_cast<std::uint32_t>(width),static_cast<std::uint32_t>(height));
    });
    desktop_input::pointer_bridge().set_event_sink([](const desktop_input::PointerDispatch &command) {
        g_input_dispatcher.pointer(command,SDL_GetTicks());
    });
    g_desktop.set_event_sink([](int input,bool down) {
        // The EE owner can grant the lease between polls. Resolve a complete
        // DOWN/UP batch against that lease before either edge is translated.
        const auto frame=ps2::frames_run();
        const auto ticks=SDL_GetTicks();
        const auto environment=desktop_input::pointer_bridge().environment();
        auto &keyboard=desktop_input::keyboard_navigation();
        g_input_dispatcher.set_menu_navigation(g_keys,keyboard.active(frame,environment),ticks);
        if(input==SDL_SCANCODE_ESCAPE) {
            if(down && !ps2::native_input_replaying() && !keyboard.request_settings_finish(environment))
                g_input_dispatcher.cancel_game_menu(ticks);
            return;
        }
        g_input_dispatcher.desktop(g_keys,input,down,ticks);
    },[] { g_input_dispatcher.revoke(at1::input::Source::pointer,0); });
    const bool focused=g_window && SDL_GetKeyboardFocus()==g_window;
    if(g_desktop.focused() && !focused) {
        g_desktop.set_focus(false);
        g_port_gate[0].suspend();g_port_gate[1].suspend();
        for(auto &buttons:g_pad_buttons)buttons.suppress();
        revoke_gameplay_actions();
    } else g_desktop.set_focus(focused);
    const bool reverted=g_settings.tick(SDL_GetTicks(),g_desktop.focused(),set_player_video);
    service_system_settings();
    const int remaining=g_settings.remaining(SDL_GetTicks());
    if(g_menu.is_open()&&(reverted||remaining!=g_preview_seconds)){g_preview_seconds=remaining;menu_paint();}

    g_desktop.publish_environment(ps2::g_options.widescreen, !g_menu.is_open() && !g_port_gate[0].blocked());
    if (!g_script.empty()) play_pad_script();
    queue_qa_map_key();
    ps2::quick_watchdog();
    take_key_card_answer();
    SDL_Event e;
    while (timed_poll_event(e)) {
        window_stage("handling a window event");
        const EventTimer event_timer{e.type};
        if ((desktop_input::desktop_event(e)||e.type==SDL_WINDOWEVENT) && !g_desktop.owns(e)) continue;
        if (e.type == SDL_WINDOWEVENT) {
            if (e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED || e.window.event == SDL_WINDOWEVENT_RESIZED ||
                e.window.event == SDL_WINDOWEVENT_MINIMIZED || e.window.event == SDL_WINDOWEVENT_HIDDEN ||
                e.window.event == SDL_WINDOWEVENT_DISPLAY_CHANGED)
                host_presentation::source_edge.configure_motion(0);
            // A window notice is not a gameplay suspension. Publishing a
            // transient false here retires the ACK and any queued click even
            // for ENTER/EXPOSED. State handles actual focus/geometry changes.
            g_desktop.handle(e, !g_menu.is_open() && !g_port_gate[0].blocked(), ps2::g_options.widescreen, ps2::frames_run());
            if(e.window.event==SDL_WINDOWEVENT_FOCUS_LOST||e.window.event==SDL_WINDOWEVENT_MINIMIZED) {
                if(g_settings.tick(SDL_GetTicks(),false,set_player_video))menu_paint();
                g_desktop.suppress();g_port_gate[0].suspend();g_port_gate[1].suspend();
                revoke_gameplay_actions();
                for (auto &buttons : g_pad_buttons) buttons.suppress();
                if(g_controls_capture>=0){g_controls_capture=-1;g_controls_note="Binding cancelled";}
                if(g_menu.capturing()){g_menu.stop_capture();g_key_note="Focus lost: binding unchanged.";menu_paint();}
            }
        }
        if (e.type == SDL_QUIT) {
            ps2::flush_memory_card();  // right away: a save made a moment ago must not wait for the emulation to wind down
            ps2::halt("window closed");
            close_menu("the window was closed");  // a game that waits for the menu must go on to see the halt
        }
        const auto cursor_pad = g_pads[0] && !g_connection_gate[0].blocked() ? SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(g_pads[0])) : -1;
        g_cursor.event(e, SDL_GetWindowID(g_window), g_desktop.focused(), cursor_pad);
        controller_button_event(e, g_controls_capture<0 && !g_menu.is_open() && (g_desktop.focused() || !g_script.empty()));
        const bool menu_owned = system_controls_event(e) || menu_event(e);
        drain_native_actions();
        if (menu_owned) {
            g_desktop.handle(e, false, ps2::g_options.widescreen, ps2::frames_run());
            drain_native_actions();
            continue;
        }
        // Sampling also retires stale pointer pulses; only the old prompt
        // observer's use of the returned snapshot is obsolete.
        (void)g_desktop.sample(ps2::frames_run());
        if ((e.type==SDL_KEYDOWN || e.type==SDL_KEYUP) && !e.key.repeat) {
            const auto marker=ps2::picture_frame();
            if (ps2::input_edge_trace::includes(marker)) {
                using Clock=ps2::tail_trace::Clock;
                const auto before=Clock::now();
                const auto ticks=SDL_GetTicks();
                const auto after=Clock::now();
                const auto key=std::uint64_t(ticks)<<32 | std::uint64_t(e.type==SDL_KEYDOWN)<<16 | unsigned(e.key.keysym.scancode);
                ps2::tail_trace::event("input-sdl-key",marker,e.key.timestamp,key,before,after);
            }
        }
        g_desktop.handle(e, !g_menu.is_open() && !g_port_gate[0].blocked(), ps2::g_options.widescreen, ps2::frames_run());
        const auto pad_id = g_pads[0] ? SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(g_pads[0])) : -1;
        const auto pad_family = g_pads[0] ? at1_host_input::family(SDL_GameControllerGetType(g_pads[0]),
            SDL_GetHintBoolean(SDL_HINT_GAMECONTROLLER_USE_BUTTON_LABELS, SDL_TRUE)) : ps2::at1_input_prompts::Device::unknown_pad;
        if(e.type==SDL_CONTROLLERAXISMOTION) {
            (void)g_desktop.sample(ps2::frames_run());
            g_input_activity.motion(e, pad_id, pad_family,
                !g_menu.is_open() && !g_port_gate[0].blocked() && !g_connection_gate[0].blocked() && (g_desktop.focused() || (!g_script.empty() && !desktop_input::desktop_event(e))));
        }
        drain_native_actions();
        if (keyboard_policy::host_keydown(e, SDL_GetWindowID(g_window), g_desktop.focused()) && e.key.keysym.scancode == SDL_SCANCODE_F11) toggle_fullscreen();
        // F1 the quick menu (menu_event), F5 quick save, F8 quick load, F9 "something is wrong here" (the game's own buttons: keys.ini,
        // host/keymap.cpp); a help key of the player's own shows the key card at once
        if (keyboard_policy::host_keydown(e, SDL_GetWindowID(g_window), g_desktop.focused())) {
            if (is_help_key(e.key.keysym.scancode))
                show_key_card((std::string("key ") + SDL_GetScancodeName(e.key.keysym.scancode) + " went down").c_str());
            if (e.key.keysym.scancode == SDL_SCANCODE_F2) cycle_look();
            if (e.key.keysym.scancode == SDL_SCANCODE_F5) request_quick(ps2::QuickKey::save);
            else if (e.key.keysym.scancode == SDL_SCANCODE_F8 || e.key.keysym.scancode == SDL_SCANCODE_F9) {
                host_presentation::source_edge.configure_motion(0);
                request_quick(e.key.keysym.scancode == SDL_SCANCODE_F8 ? ps2::QuickKey::load : ps2::QuickKey::report);
            }
        }
        if (e.type == SDL_WINDOWEVENT && (e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED || e.window.event == SDL_WINDOWEVENT_EXPOSED) && g_overlay_on)
            menu_paint();  // the panel for the new size
        if (e.type == SDL_WINDOWEVENT && (e.window.event == SDL_WINDOWEVENT_FOCUS_GAINED || e.window.event == SDL_WINDOWEVENT_FOCUS_LOST)) {
            if (e.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) {
                g_focus_gained_ticks = SDL_GetTicks();
                sync_menu_stick(0); sync_menu_stick(1);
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
    if (g_menu_redraw && !g_scheduled_gpu) menu_show_again();
    if (ps2::hitch::on() && ps2::hitch::ms_since(after_events) > ps2::hitch::threshold_ms() / 3)
        std::fprintf(stderr, "[hitch] reading the controllers and the notice took %.1f ms%s", ps2::hitch::ms_since(after_events), "\n");
}

void present() {
    ps2::present_frame();
}

double audio_seconds() { return static_cast<double>(SDL_GetPerformanceCounter()) / static_cast<double>(SDL_GetPerformanceFrequency()); }

double queued_ms() { return g_pipe ? g_pipe->queued_ms() : 0.0; }  // the game's sound waiting for the device, in milliseconds of game time

void write_audio_dumps();
void note_audio();

// PS2_NO_LIMIT=1 (docs/speed.md): a window run goes as fast as it can, with no wait for the sound device and no wait for the clock, to
// measure what the processor threads and the graphics chip can do. The sound plays out of step (it is dropped when it runs too far
// behind). Off unless set; "0" counts as off.
bool no_limit() {
    static const bool on = [] {
        const std::string value = ps2::os::env("PS2_NO_LIMIT");
        const bool set = !value.empty() && value != "0";
        if (set) std::fprintf(stderr, "[pace] PS2_NO_LIMIT is set: the game runs with no speed limit; the sound plays out of step\n");
        return set;
    }();
    return on;
}

// PS2_PACE=audio: the sound device paces the game (the game waits while more than ~80 ms of sound is waiting), as before. A device
// that takes its sound in large blocks (wireless headsets over WASAPI) then makes the frames uneven: seven of 20 ms, one of 30 ms, one
// of 3 ms, about six times a second (measured with Urban Reign and a Corsair HS80), which shows as judder in every camera pan even
// at a steady 50 fps. By default the clock paces the game instead, one frame every 1/50 or 1/60 s, and the sound only steers that
// clock: frames up to 1% longer while more sound than the clock target is waiting, up to 1% shorter while less. The sound stretcher still
// covers a game that runs slow.
bool audio_paced() {
    static const bool on = ps2::os::env("PS2_PACE") == "audio";
    return on;
}

// Keep the SDL performance-counter deadline; avoid the coarse Windows sleep
// quantum on the long part of the wait when a high-resolution timer is available.
void wait_until(std::uint64_t target) {
    const std::uint64_t frequency = SDL_GetPerformanceFrequency();
#ifdef _WIN32
    if (host_simulation::try_wait_for_windows_deadline(target, frequency, SDL_GetPerformanceCounter)) return;
#endif
    host_simulation::wait_for_deadline_fallback(target, frequency, SDL_GetPerformanceCounter,
                                               SDL_Delay, std::this_thread::yield);
}

#ifdef PS2_GPU
bool wait_for_original_deadline(bool held_marker, std::uint32_t observed_wake) {
    namespace hp = host_presentation;
    using namespace std::chrono_literals;
    const bool clocked=hp::source_edge.original_clocked();
    const bool held_motion=held_marker && hp::source_edge.motion_hz()!=0;
    if ((!clocked && !held_motion) ||
        ps2::render_wake_ticket()!=observed_wake) return false;
    namespace gpu = ps2::renderer::gpu;
    // The protected turn also accounts for the presentation cap, which can
    // still be closed after the original's motion stamp has passed.
    auto deadline=held_motion ? gpu::prepared_original().deadline : gpu::scheduled_source_deadline();
    const auto now=hp::Clock::now();
    if (clocked) {
        const auto acquire=gpu::scheduled_source_acquire_wake();
        if (acquire>now && acquire<deadline) deadline=acquire;
        if (held_marker) {
            const auto handoff=gpu::protected_source_acquire_until();
            if (handoff>now && (deadline<=now || handoff<deadline)) deadline=handoff;
        }
    }
    const auto remaining=deadline-now;
    // Switch before the short millisecond ring wait can overshoot an exact
    // original. A queued marker needs short slices even when further away.
    if (remaining<=hp::Clock::duration{} || (!held_marker && remaining>6ms) ||
        ps2::render_wake_ticket()!=observed_wake) return false;
    // Keep polling SDL during idle waits and checking ring pressure behind a held marker.
    const auto limit=clocked && !held_marker ? 4ms : 2ms;
    const auto slice=std::min(remaining,std::chrono::duration_cast<hp::Clock::duration>(limit));
    return ps2::wait_render_deadline(now+slice,observed_wake,held_marker,clocked);
}
#endif

// Optional clock-paced source staging. The target already belongs to the EE
// wait. Publish it before the exact queued marker, without moving that wait.
struct TimedSourcePost {
    using Clock = std::chrono::steady_clock;
    std::uint64_t source, epoch;
    Clock::time_point &begin, &end;

    void post(std::uint64_t target = 0, std::uint64_t frequency = 0, bool clock_only_wait = false) const {
        if (frequency) {
            const auto natural = host_simulation::observe_deadline(target, frequency,
                SDL_GetPerformanceCounter, Clock::now);
            const auto nominal = std::chrono::ceil<Clock::duration>(std::chrono::seconds(1)) /
                                 host_simulation::Clock::source_hz(ps2::g_options.pal);
            const auto observed=host_presentation::source_edge.motion_hz()==360 ? Clock::now() : Clock::time_point{};
            host_presentation::source_edge.time_motion_source(epoch, source, natural, nominal, observed, clock_only_wait);
        }
        begin = Clock::now();
        {
            const ps2::hitch_history::Scope post("source-post", "ee", source);
            ps2::post_present();
        }
        end = Clock::now();
    }
};

void pace(const TimedSourcePost *staged = nullptr) {
    if (no_limit()) {
        if (staged) staged->post();
        return;
    }
    const auto pacing=g_simulation_clock.pacing(g_audio.id()!=0, audio_paced(), g_pipe && g_pipe->full());
    using Pacing=host_simulation::Clock::Pacing;
    const auto wait_clock = [&](std::uint64_t period, std::uint64_t frequency, bool clock_only_wait) {
        const auto target = g_simulation_clock.deadline(SDL_GetPerformanceCounter(), period);
        if (staged) staged->post(target, frequency, clock_only_wait);
        const ps2::hitch_history::Scope wait("clock-wait", "ee", staged ? staged->source : 0, target, frequency);
        wait_until(target);
    };
    if (pacing==Pacing::steered_clock) {
        g_pipe->frame(audio_seconds());
        const double started = audio_seconds();
        const auto frequency = SDL_GetPerformanceFrequency();
        const auto queued = g_pipe->queued_ms();
        const auto period = host_simulation::Clock::steered_period(frequency, ps2::g_options.pal, queued);
        // The producer cannot add more audio while it waits on this clock.
        wait_clock(period, frequency, queued <= host_simulation::Clock::audio_ceiling_ms);
        // a device that takes far less than the game makes (or none at all) must still hold the game: the old wait, as a ceiling
        const double hold = audio_seconds();
        {
            const ps2::hitch_history::Scope wait("audio-ceiling", "ee", staged ? staged->source : 0, 0, 0,
                                                std::chrono::milliseconds(1));
            while (g_audio.id() && g_pipe->queued_ms() > host_simulation::Clock::audio_ceiling_ms &&
                   audio_seconds() - hold < host_simulation::Clock::audio_timeout_seconds) SDL_Delay(1);
        }
        const double waited = audio_seconds() - started;
        g_pipe->note_wait(waited);
        note_audio();
        if (g_simulation_clock.audio_wait_finished(audio_seconds() - hold)) {
            std::fprintf(stderr, "[audio] the sound device took no sound for a second (unplugged?); the clock paces the game until it does\n");
        }
        return;
    }
    if (pacing==Pacing::audio_device) {
        if (staged) staged->post(); // this branch cannot prove an exact future edge
        // The audio device clock paces emulation: wait while more than ~80 ms of sound is waiting. The pipe times the game between
        // the frames (how much it slows down decides how much the sound is stretched) and does not count this wait as slowness.
        g_pipe->frame(audio_seconds());
        const double started = audio_seconds();
        {
            const ps2::hitch_history::Scope wait("audio-device", "ee", staged ? staged->source : 0, 0, 0,
                                                std::chrono::milliseconds(1));
            while (g_audio.id() && g_pipe->full() &&
                   audio_seconds() - started < host_simulation::Clock::audio_timeout_seconds) SDL_Delay(1);  // at most a second: a stopped device must not hold the game
        }
        const double waited = audio_seconds() - started;
        g_pipe->note_wait(waited);
        note_audio();
        if (g_simulation_clock.audio_wait_finished(waited)) std::fprintf(stderr, "[audio] the sound device took no sound for a second (unplugged?); the clock paces the game until it does\n");
        return;
    }
    const std::uint64_t frequency = SDL_GetPerformanceFrequency();
    const std::uint64_t period = host_simulation::Clock::period(frequency, ps2::g_options.pal);
    // Use the same exact deadline wait without an audio device. SDL_Delay's
    // integer-ms floor previously returned early, left g_last in the future,
    // then unsigned now-g_last reset the phase on the next fast frame.
    wait_clock(period, frequency, !g_audio.id());
}

double process_cpu_seconds() {
#ifdef _WIN32
    FILETIME created, exited, kernel, user;
    GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user);
    const auto ticks = [](const FILETIME &t) { return static_cast<double>((static_cast<std::uint64_t>(t.dwHighDateTime) << 32) | t.dwLowDateTime); };
    return (ticks(kernel) + ticks(user)) / 1e7;
#else
    rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
    return static_cast<double>(usage.ru_utime.tv_sec + usage.ru_stime.tv_sec) + static_cast<double>(usage.ru_utime.tv_usec + usage.ru_stime.tv_usec) / 1e6;
#endif
}

double resident_mb() {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS counters{};
    GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof counters);
    return static_cast<double>(counters.WorkingSetSize) / (1024.0 * 1024.0);
#elif defined(__APPLE__)
    mach_task_basic_info_data_t info{};
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, reinterpret_cast<task_info_t>(&info), &count) != KERN_SUCCESS) return 0.0;
    return static_cast<double>(info.resident_size) / (1024.0 * 1024.0);
#else
    long pages = 0, resident = 0;
    if (std::FILE *f = std::fopen("/proc/self/statm", "r")) {
        if (std::fscanf(f, "%ld %ld", &pages, &resident) != 2) resident = 0;
        std::fclose(f);
    }
    return static_cast<double>(resident) * static_cast<double>(sysconf(_SC_PAGESIZE)) / (1024.0 * 1024.0);
#endif
}

void show_speed() {
    static std::uint64_t start = 0;
    static double cpu_start = 0.0, gpu_start = 0.0;
    static host_presentation::Snapshot seen;
    const std::uint64_t now = SDL_GetPerformanceCounter();
    if (!start) {
        start = now;
        cpu_start = process_cpu_seconds();
        gpu_start = ps2::gpu_busy_ms();
        seen = host_presentation::boundary.snapshot();
    }
    const double seconds = static_cast<double>(now - start) / static_cast<double>(SDL_GetPerformanceFrequency());
    if (seconds < 1.0) return;
    const auto current = host_presentation::boundary.snapshot();
    const double cpu = process_cpu_seconds(), gpu = ps2::gpu_busy_ms();
    const auto gaps = current.intervals-seen.intervals;
    char frame[160] = "present dt n/a";
    if (gaps) std::snprintf(frame,sizeof frame,"present dt %.1f ms; recent %zu median/p95/p99/max %.1f/%.1f/%.1f/%.1f",(current.interval_ms-seen.interval_ms)/gaps,current.recent_intervals,current.median_ms,current.p95_ms,current.p99_ms,current.max_ms);
    char title[384],present_rate[64];
    std::snprintf(present_rate,sizeof present_rate,"present %.1f FPS",double(current.presents-seen.presents)/seconds);
    const double queued = queued_ms();
    char stretched[40] = "";
    if (g_pipe && g_pipe->tempo() < 0.995) std::snprintf(stretched, sizeof stretched, ", stretched x%.1f", 1.0 / g_pipe->tempo());
    // Process CPU seconds/wall seconds is occupied CPU CORES, not machine load.
    // gpu_busy_ms is the renderer's sampled GPU-time estimate, not utilization.
    std::snprintf(title, sizeof title, "EE/vblank %.1f Hz | %s | %s | CPU %.2f cores | GPU-time est %.1f ms/s | RAM %.0f MB | audio %.0f ms%s",
                  double(current.ee-seen.ee)/seconds,present_rate,frame,
                  (cpu-cpu_start)/seconds,std::max(0.0,gpu-gpu_start)/seconds,resident_mb(),queued,stretched);
    g_speed_title = title;
    refresh_title();
    start = now;
    seen = current;
    cpu_start = cpu;
    gpu_start = gpu;
}

// PS2_PRESENT_LOG=1: once a second, how long the emulation thread waited per frame for the window thread (post_present: the
// window thread is two pictures behind) and for the sound (pace), and how the window thread's time was spent (docs/speed.md).
struct WaitLog {
    using Clock = std::chrono::steady_clock;
    bool on = std::getenv("PS2_PRESENT_LOG") != nullptr;
    Clock::time_point since = Clock::now();
    double post = 0, sound = 0, seen_working = 0, seen_idle = 0;
    std::atomic<double> working{0}, idle{0};  // written by the window thread, read by the emulation thread
    std::uint32_t frames = 0;
    static double ms(Clock::time_point from) { return std::chrono::duration<double, std::milli>(Clock::now() - from).count(); }
    void emulation_frame() {
        if (++frames < 60) return;
        const double seconds = std::chrono::duration<double>(Clock::now() - since).count();
        std::fprintf(stderr, "[waits] %.1f frames/s; emulation thread per frame: waiting for the window thread %.2f ms, for the sound %.2f ms; window thread per second: rendering %.0f ms, no work %.0f ms\n",
                     frames / seconds, post / frames, sound / frames, (working.load() - seen_working) / seconds, (idle.load() - seen_idle) / seconds);
        since = Clock::now();
        post = sound = 0;
        seen_working = working.load();
        seen_idle = idle.load();
        frames = 0;
    }
};
WaitLog g_waits;

// PS2_FRAME_LOG=<file>: one line per emulated frame, to find what happens when a scene suddenly gets slow (docs/speed.md, the arena).
// Columns: frame number, milliseconds since the previous frame, CPU milliseconds all the threads used meanwhile, milliseconds the emulation
// thread waited for the window thread and for the sound, shapes drawn, sound queued (ms).
struct FrameLog {
    // Long QA captures can retain their log in the CRT buffer until the EE stops.
    // The usual live timing stream still flushes every 60 frames.
    static constexpr std::size_t deferred_buffer_size = 4 * 1024 * 1024;
    std::FILE *file = nullptr;
    std::unique_ptr<char[]> deferred_buffer;
    std::uint64_t last_counter = 0, last_prims = 0;
    double last_cpu = 0;
    bool start() {
        // The embedded player clears inherited PS2_* before invoking the game.
        // Do not inspect the environment or touch files during static initialization.
        const std::string path = ps2::os::env("PS2_FRAME_LOG");
        if (path.empty()) return true;
        file = ps2::os::open(path, "wx");
        if (!file) {
            std::fprintf(stderr, "[frame-timing] cannot create a new timing log\n");
            return false;
        }
        if (ps2::os::env("AT1_FRAME_LOG_DEFER_FLUSH_QA") == "1") {
            deferred_buffer = std::make_unique_for_overwrite<char[]>(deferred_buffer_size);
            if (std::setvbuf(file, deferred_buffer.get(), _IOFBF, deferred_buffer_size) != 0) {
                std::fprintf(stderr, "[frame-timing] cannot set the QA timing buffer\n");
                finish();
                return false;
            }
            std::fputs("[frame-timing] QA deferred disk flush enabled\n", stderr);
        }
        last_counter = last_prims = 0;
        last_cpu = 0;
        std::fprintf(file, "frame wall_ms cpu_ms wait_window_ms wait_sound_ms shapes audio_ms\n");
        return true;
    }
    void finish() {
        if (file) std::fclose(file);
        file = nullptr;
        deferred_buffer.reset();
    }
    void frame(double wait_window_ms, double wait_sound_ms, double queued_ms) {
        const std::uint64_t now = SDL_GetPerformanceCounter();
        const double cpu = process_cpu_seconds();
        const std::uint64_t prims = ps2::primitives_drawn();
        const auto source = ps2::frames_run();
        if (last_counter) {
            const ps2::hitch_history::Scope row("frame-log-row", "ee", source, 0, 0, std::chrono::milliseconds(1));
            std::fprintf(file, "%llu %.2f %.2f %.2f %.2f %llu %.0f\n", static_cast<unsigned long long>(source),
                         static_cast<double>(now - last_counter) * 1000.0 / static_cast<double>(SDL_GetPerformanceFrequency()), (cpu - last_cpu) * 1000.0,
                         wait_window_ms, wait_sound_ms, static_cast<unsigned long long>(prims - last_prims), queued_ms);
        }
        last_counter = now;
        last_cpu = cpu;
        last_prims = prims;
        if (!deferred_buffer && source % 60 == 0) {
            const ps2::hitch_history::Scope flush("frame-log-flush", "ee", source, 0, 0, std::chrono::milliseconds(1));
            std::fflush(file);
        }
    }
};
FrameLog g_frame_log;

void on_vblank() {
    host_presentation::boundary.ee_vblank();
    show_speed();
    poll();
    present();
    pace();
    if (g_frame_log.file) g_frame_log.frame(0.0, 0.0, queued_ms());
    if (g_menu.is_open()) {  // the quick menu: this thread is the window's too, so it answers the window while the game waits
        const double since = audio_seconds();
        while (g_menu.is_open()) {
            poll();
            SDL_Delay(10);
        }
        if (g_pipe) g_pipe->note_wait(audio_seconds() - since);  // the wait is no slowness of the game: no stretched sound after it
        g_simulation_clock.reset();
    }
}

// The quick menu with threads: the emulation thread waits here, at the end of its frame, until the menu closes.
void hold_for_menu() {
    if (!g_menu_hold.load(std::memory_order_acquire)) return;
    const ps2::hitch_history::Scope hold("menu-hold", "ee", ps2::frames_run());
    const double since = audio_seconds();
    while (g_menu_hold.load(std::memory_order_acquire)) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    if (g_pipe) g_pipe->note_wait(audio_seconds() - since);  // the wait is no slowness of the game: no stretched sound after it
    g_simulation_clock.reset();
}

// PS2_AUDIO_DUMP=<file.wav>: produced PCM before the final output trim and background mute, without underrun padding.
// PS2_AUDIO_HEARD=<file.wav>: callback PCM after both gains, including silence once playback starts; not a device loopback.
// Both are 48000 Hz 16-bit stereo. The header is brought up to date
// about once a second, so a run that is killed keeps a file that plays up to there.
class WavOut {
public:
    ~WavOut() { close(); }
    bool open(const std::string &path) {
        file_ = ps2::os::open(path, "wb");
        if (!file_) std::fprintf(stderr, "[audio] cannot write %s\n", path.c_str());
        path_ = path;
        if (file_) header();
        return file_ != nullptr;
    }
    void write(const std::int16_t *samples, std::size_t frames) {
        if (!file_ || frames_ + frames > (0xFFFFFFFFull - 36) / 4) return;
        std::fwrite(samples, 4, frames, file_);
        frames_ += frames;
        if (frames_ - synced_ >= 48000) header();
    }
    void close() {
        if (!file_) return;
        header();
        std::fclose(file_);
        file_ = nullptr;
        std::fprintf(stderr, "[audio] wrote %llu samples (%.2f s) to %s\n", static_cast<unsigned long long>(frames_), static_cast<double>(frames_) / 48000.0, path_.c_str());
    }

private:
    void header() {
        const std::uint32_t bytes = static_cast<std::uint32_t>(frames_ * 4);
        const std::uint32_t words[] = {0x46464952u, 36 + bytes, 0x45564157u, 0x20746D66u, 16, 0x00020001u, 48000, 48000 * 4, 0x00100004u, 0x61746164u, bytes};
        std::fseek(file_, 0, SEEK_SET);
        std::fwrite(words, 4, sizeof words / 4, file_);
        std::fseek(file_, 0, SEEK_END);
        std::fflush(file_);
        synced_ = frames_;
    }
    std::FILE *file_ = nullptr;
    std::string path_;
    std::uint64_t frames_ = 0, synced_ = 0;
};

WavOut g_dump, g_heard;

// PS2_AUDIO_PUSHLOG=<file>: when the sound chip pushed its sound and when each video frame ended (time in seconds, kind and size, waiting
// ms, frame), written at the end. tests/stretch_test.cpp replay <file> runs the sound pipe on the real timing (docs/sound.md).
struct PushLog {
    struct Row {
        double time;
        int kind, frames;
        float waiting;
        unsigned frame;
    };
    std::vector<Row> rows;
    std::string path = ps2::os::env("PS2_AUDIO_PUSHLOG");
    void add(int kind, int frames, double now) {
        if (!path.empty()) rows.push_back({now, kind, frames, static_cast<float>(queued_ms()), static_cast<unsigned>(ps2::frames_run())});
    }
    void write() {
        if (path.empty()) return;
        if (std::FILE *f = ps2::os::open(path, "w")) {
            for (const Row &r : rows) std::fprintf(f, "%.6f %d %.1f %u\n", r.time, r.kind * 100000 + r.frames, static_cast<double>(r.waiting), r.frame);
            std::fclose(f);
        }
        path.clear();
    }
};
PushLog g_pushlog;

struct Tone {
    int hz, ms;
};
constexpr Tone kBeepSaved[] = {{1047, 90}};
constexpr Tone kBeepLoaded[] = {{784, 80}, {0, 40}, {1047, 80}};
constexpr Tone kBeepReport[] = {{1047, 70}, {0, 40}, {784, 70}, {0, 40}, {523, 110}};
constexpr Tone kBeepTrouble[] = {{196, 300}};
bool g_beep_running = false;

// Adds the tone that was asked for to the game's sound (48000 Hz stereo), in place. Runs on the sound device's thread.
void mix_beep(std::int16_t *samples, std::size_t frames) {
    static const Tone *seq = nullptr;
    static std::size_t count = 0, index = 0;
    static int left = 0, total = 0;
    static double phase = 0.0;
    const int kind = g_beep_request.exchange(0);
    // The callback's applied mode is stable for this whole block. Drop old host
    // notifications while direct; never modify original game sound effects.
    if(g_pipe&&!g_pipe->rendering_adaptive()) {
        seq=nullptr;count=index=0;left=total=0;phase=0.0;g_beep_running=false;return;
    }
    if (kind < 0) { seq = nullptr; count = index = 0; left = total = 0; phase = 0.0; }
    else if (kind > 0) {
        seq = kind == 1 ? kBeepSaved : kind == 2 ? kBeepLoaded : kind == 3 ? kBeepReport : kBeepTrouble;
        count = kind == 1 ? std::size(kBeepSaved) : kind == 2 ? std::size(kBeepLoaded) : kind == 3 ? std::size(kBeepReport) : std::size(kBeepTrouble);
        index = 0;
        total = left = seq[0].ms * 48;
        phase = 0.0;
    }
    g_beep_running = seq != nullptr;
    for (std::size_t i = 0; seq && i < frames; ++i) {
        while (left == 0) {
            if (++index >= count) {
                seq = nullptr;
                g_beep_running = false;
                return;
            }
            total = left = seq[index].ms * 48;
            phase = 0.0;
        }
        const int position = total - left--;
        if (!seq[index].hz) continue;
        const double ramp = std::min({1.0, position / 240.0, left / 240.0});  // 5 ms in and out, so the tone does not click
        const int v = static_cast<int>(std::sin(phase) * ramp * 3500.0);
        phase += 2.0 * 3.14159265358979 * seq[index].hz / 48000.0;
        for (int ch = 0; ch < 2; ++ch) samples[i * 2 + ch] = static_cast<std::int16_t>(std::clamp(samples[i * 2 + ch] + v, -32768, 32767));
    }
}

// The sound chip's batches of 32 frames arrive here on the emulation thread.
void queue_audio(const std::int16_t *samples, std::size_t frames) {
    const double now = audio_seconds();
    g_pushlog.add(0, static_cast<int>(frames), now);
    g_pipe->push(samples, frames, now);
}

// The sound device asks for its next block (its own thread): the pipe hands over the game's sound, stretched when the game is slow,
// and the tone for F5, F8 and F9 is mixed on top.
void audio_callback(void *, Uint8 *stream, int length) {
    static thread_local bool named = false;  // the sound device's own thread
    if (!named) {
        named = true;
        ps2::crash::enter_thread(ps2::crash::Thread::Sound);
    }
    ps2::crash::test_poll(ps2::crash::Thread::Sound);
    g_pipe->render(reinterpret_cast<std::int16_t *>(stream), static_cast<std::size_t>(length) / 4, audio_seconds(), mix_beep);
}

// Keep open/close and audio subsystem init/quit on their owner (SDL2 WASAPI
// balances COM initialization on the calling thread). Close joins the callback.
// The owner trace is not a probe of SDL's automatic WASAPI default rebind.
struct AudioOutputOps {
    bool missing_reported=false;
    std::string requested_name; // owned UTF-8; window owner only, never callback
    ps2sound::OutputOwnerTrace trace;
    auto trace_scope(ps2sound::OutputOwnerTrace::Entry entry) {
        if(trace.enabled()) {
            entry.frame=ps2::frames_run();
            return ps2sound::OutputOwnerTrace::Scope(&trace,entry);
        }
        return ps2sound::OutputOwnerTrace::Scope(nullptr,entry);
    }
    template<class Call> auto trace_call(const char* kind,Call call) {
        auto scope=trace_scope({kind});
        const auto r=call();
        // Return values are phase-specific (SDL device ID or success flag).
        scope.result(static_cast<std::uint32_t>(r));
        return r;
    }
    static bool enumerate(std::vector<std::string>& names) {
        names.clear();const int count=SDL_GetNumAudioDevices(0);
        if(count<0||count>4096)return false;
        for(int i=0;i<count;++i) {
            const char* value=SDL_GetAudioDeviceName(i,0);
            if(!value)return false; // incomplete inventory cannot prove uniqueness
            std::string copy(value); // SDL owns/invalidate its returned pointer
            // Unselectable names cannot match any valid configured identity.
            // Keep other endpoints usable without trimming/aliasing their names.
            if(copy.empty())continue;
            try{at1_player_settings::valid_audio_device(copy);}
            catch(const std::runtime_error&){continue;}
            names.push_back(std::move(copy));
        }
        return true;
    }
    std::uint16_t buffer_frames=1024; // frozen startup request; hotplug keeps it
    std::uint32_t open() {
        auto attempt=trace_scope({"open_attempt"});
        // Audio is optional for starting the player. A missing backend can
        // recover on a later poll without recreating the window or game state.
        if(!(SDL_WasInit(SDL_INIT_AUDIO)&SDL_INIT_AUDIO)&&
            !trace_call("sdl_init_audio",[]{return SDL_InitSubSystem(SDL_INIT_AUDIO)==0;})) {
            if(!missing_reported)std::fprintf(stderr,"[audio] backend unavailable, game stays clock-paced; retrying: %s\n",SDL_GetError());
            missing_reported=true;return 0;
        }
        SDL_AudioSpec want{},have{};want.freq=48000;want.format=AUDIO_S16SYS;
        want.channels=2;want.samples=buffer_frames;want.callback=audio_callback;
        if(!requested_name.empty()) {
            std::vector<std::string> names;
            bool valid=true;try{at1_player_settings::valid_audio_device(requested_name);}catch(...){valid=false;}
            const bool listed=valid&&trace_call("enumerate_before_open",[&]{return enumerate(names);});
            const auto matches=std::count(names.begin(),names.end(),requested_name);
            if(!listed||matches!=1) {
                if(!missing_reported)std::fprintf(stderr,"[audio] selected output is invalid, unavailable or ambiguous; staying silent, not switching to default\n");
                missing_reported=true;return 0;
            }
        }
        const auto id=trace_call("sdl_open",[&]{
            return SDL_OpenAudioDevice(requested_name.empty()?nullptr:requested_name.c_str(),0,&want,&have,0);
        });
        if(!id) {
            if(!missing_reported)std::fprintf(stderr,"[audio] output unavailable, game stays clock-paced; retrying configured output: %s\n",SDL_GetError());
            missing_reported=true;return 0;
        }
        if(!requested_name.empty()) {
            std::vector<std::string> names;
            if(!trace_call("enumerate_after_open",[&]{return enumerate(names);})||std::count(names.begin(),names.end(),requested_name)!=1) {
                close(id); // still paused: no callback/source consumed
                if(!missing_reported)std::fprintf(stderr,"[audio] selected output changed during open; staying silent and retrying\n");
                missing_reported=true;return 0;
            }
        }
        if(have.freq!=want.freq||have.format!=want.format||have.channels!=want.channels) {
            close(id);
            if(!missing_reported)std::fprintf(stderr,"[audio] refused incompatible callback format; original game continues silently\n");
            missing_reported=true;return 0;
        }
        missing_reported=false;
        SDL_AudioSpec device{};char *name=nullptr;
        if(!requested_name.empty())
            std::fprintf(stderr,"[audio] selected output %s (%s); callback PCM16 stereo 48000 Hz, %u requested frames\n",requested_name.c_str(),or_unknown(SDL_GetCurrentAudioDriver()),unsigned(buffer_frames));
        else if(trace_call("sdl_default_info",[&]{return SDL_GetDefaultAudioInfo(&name,&device,0)==0;}))
            std::fprintf(stderr,"[audio] default output %s (%s): %d Hz, %d channels; callback PCM16 stereo 48000 Hz\n",or_unknown(name),or_unknown(SDL_GetCurrentAudioDriver()),device.freq,device.channels);
        else std::fprintf(stderr,"[audio] default output connected (%s); callback PCM16 stereo 48000 Hz\n",or_unknown(SDL_GetCurrentAudioDriver()));
        SDL_free(name);
        attempt.result(id);
        return id; // SDL opens paused, so g_pipe is not being consumed yet
    }
    void close(std::uint32_t id) {
        auto scope=trace_scope({.kind="sdl_close",.which=id});
        SDL_CloseAudioDevice(id);
    }
    void flush() {
        auto scope=trace_scope({"fifo_discontinuity"});
        if(g_pipe)g_pipe->device_discontinuity();
        g_beep_request.store(-1);
    }
    void resume(std::uint32_t id) {
        auto scope=trace_scope({.kind="sdl_resume",.which=id});
        SDL_PauseAudioDevice(id,0);
    }
};
AudioOutputOps g_audio_ops;
ps2sound::OutputChoiceCache g_audio_choices;
bool start_audio_output() {
    g_audio_ops.trace.reset(ps2::os::env("AT1_AUDIO_OWNER_TRACE")=="1");
    auto scope=g_audio_ops.trace_scope({"startup"});
    const bool started=g_audio.start(SDL_GetTicks64(),g_audio_ops);
    scope.result(g_audio.id());
    return started;
}
void stop_audio_output() {
    {
        auto scope=g_audio_ops.trace_scope({"shutdown"});
        g_audio.stop(g_audio_ops); // callback finishes before dumps/statistics close
    }
    g_audio_ops.trace.dump(stderr,!g_audio_ops.requested_name.empty());
}
void recover_audio_device() {
    if(!g_pipe)return;
    const auto now=SDL_GetTicks64();
    if(!g_audio_ops.trace.enabled()) {g_audio.poll(now,g_audio_ops);return;}
    if(!g_audio.retry_due(now))return; // no trace rows for ordinary polls
    auto scope=g_audio_ops.trace_scope({"recovery_poll"});
    g_audio.poll(now,g_audio_ops);
    scope.result(g_audio.id());
}
void audio_device_event(const SDL_AudioDeviceEvent&e) {
    // ADDED.which is an enumeration index; REMOVED.which is an opened ID or 0.
    const bool removed=e.type==SDL_AUDIODEVICEREMOVED;
    const auto before=g_audio_ops.trace.enabled()?g_audio.id():0;
    auto scope=g_audio_ops.trace_scope({.kind=removed?"sdl_removed":"sdl_added",.which=e.which,.before=before,
                                     .event_ms=e.timestamp,.capture=e.iscapture!=0});
    if(!e.iscapture)g_audio_choices.invalidate();
    if(removed)g_audio.removed(e.which,e.iscapture!=0,SDL_GetTicks64(),g_audio_ops);
    else if(e.type==SDL_AUDIODEVICEADDED)g_audio.added(e.iscapture!=0,SDL_GetTicks64());
    if(g_audio_ops.trace.enabled())scope.result(g_audio.id());
}

void write_audio_dumps() {
    static std::vector<std::int16_t> chunk;
    if (g_pipe->device_tap.on) {
        chunk.clear();
        g_pipe->device_tap.take(chunk);
        g_dump.write(chunk.data(), chunk.size() / 2);
    }
    if (g_pipe->heard_tap.on) {
        chunk.clear();
        g_pipe->heard_tap.take(chunk);
        g_heard.write(chunk.data(), chunk.size() / 2);
    }
}

// SDL owner only, UI editing never opens/closes output or changes startup routing.
bool enumerate_audio_choices(std::vector<std::string>& names) {
    return g_audio_ops.trace_call("enumerate_audio_choices",[&]{return AudioOutputOps::enumerate(names);});
}
std::string audio_output_label(const std::string& exact) {
    g_audio_choices.refresh(SDL_GetTicks64(),enumerate_audio_choices);
    return ps2sound::output_choice_label(g_audio_choices.choices(),exact);
}

// Keep missing selected names until the user explicitly moves to another choice.
bool select_audio_output(host_settings::Video& video,int step,std::string& note) {
    g_audio_choices.refresh(SDL_GetTicks64(),enumerate_audio_choices,true);
    const bool listed=g_audio_choices.listed();
    const auto& choices=g_audio_choices.choices();
    auto found=std::find(choices.begin(),choices.end(),video.audio_device);
    std::size_t index=0;
    if(found!=choices.end()) {
        index=std::size_t(found-choices.begin());
        if(step<0)index=index?index-1:choices.size()-1;
        else index=(index+1)%choices.size();
    }
    video.audio_device=choices[index];video.audio_device_known=true;
    note=listed?"":"Names unavailable: default only";
    return true;
}

// once per video frame (from pace): the dump files, and a line when the sound had to stop for lack of sound
void note_audio() {
    static std::uint64_t seen = 0, last_report = 0;
    write_audio_dumps();
    g_pushlog.add(1, 0, audio_seconds());
    const std::uint64_t dry = g_pipe->stats().dry;
    const std::uint64_t now = SDL_GetPerformanceCounter();
    if (dry > seen && (!last_report || now - last_report > 5 * SDL_GetPerformanceFrequency())) {
        std::fprintf(stderr, "[audio] the sound ran dry at frame %llu (%llu times so far): the game runs slower than real time%s\n", static_cast<unsigned long long>(ps2::frames_run()),
                     static_cast<unsigned long long>(dry), g_pipe->adaptive_requested() ? " than the sound can be stretched to" : "");
        last_report = now;
    }
    seen = dry;
}

// at the end of a window run: how much sound the game made, how it was played, and how much silence there was
void finish_audio() {
    stop_audio_output();
    if (g_pipe) {
        write_audio_dumps();
        const ps2sound::PipeStats s = g_pipe->stats();
        const double wall = s.first >= 0.0 ? s.last - s.first : 0.0;
        std::fprintf(stderr, "[audio] the device got %.2f s of sound in %.2f s; the queue ran dry %llu times (about %.2f s of silence in between), %llu samples dropped\n",
                     static_cast<double>(s.pushed) / 48000.0, wall, static_cast<unsigned long long>(s.dry), static_cast<double>(s.silence) / 48000.0,
                     static_cast<unsigned long long>(s.dropped));
        if (g_pipe->adaptive_requested())
            std::fprintf(stderr, "[audio] stretching: %.2f s of game sound played as %.2f s, %.2f s of that stretched (slowest tempo x%.2f; %.2f s at the limit of x%.1f, where it runs dry like without stretching)\n",
                         s.consumed / 48000.0, static_cast<double>(s.played) / 48000.0, static_cast<double>(s.stretched) / 48000.0, 1.0 / s.slowest,
                         static_cast<double>(s.at_cap) / 48000.0, g_pipe->config().max_ratio);
        else
            std::fprintf(stderr, "[audio] stretching is off (PS2_AUDIO_STRETCH=0)\n");
        g_pushlog.write();
        g_dump.close();
        g_heard.close();
    }
}

}

void poll_input() { poll(); }

// Standalone startup-only inventory. No game, device open, microphone or provider
// configuration; preserve an already-initialized audio subsystem for test callers.
int list_audio_outputs(std::ostream& out) {
    const auto json=[&](const char* value) {
        out<<'"';
        for(const unsigned char ch:std::string(value?value:"")) {
            if(ch=='"'||ch=='\\')out<<'\\'<<char(ch);
            else if(ch<32) {constexpr char hex[]="0123456789abcdef";out<<"\\u00"<<hex[ch>>4]<<hex[ch&15];}
            else out<<char(ch);
        }
        out<<'"';
    };
    const bool initialized=SDL_WasInit(SDL_INIT_AUDIO)!=0;
    if(!initialized&&SDL_InitSubSystem(SDL_INIT_AUDIO)!=0) {
        out<<"{\"format\":\"at1-audio-outputs-v1\",\"error\":";json(SDL_GetError());out<<"}\n";return 1;
    }
    std::vector<std::string> names;const bool listed=AudioOutputOps::enumerate(names);
    out<<"{\"format\":\"at1-audio-outputs-v1\",\"default_request\":\"\",\"enumeration_available\":"<<(listed?"true":"false")<<",\"devices\":[";
    bool comma=false;if(listed)for(const auto& name:names) {
        if(comma)out<<',';comma=true;out<<"{\"name\":";json(name.c_str());
        out<<",\"unique\":"<<(std::count(names.begin(),names.end(),name)==1?"true":"false")<<'}';
    }
    out<<"]}\n";
    if(!initialized)SDL_QuitSubSystem(SDL_INIT_AUDIO);
    return 0;
}

// Diagnostic only: native CPU/GPU readback on the SDL/render owner. A failed
// adapter/path is visible and never replaced with stale/zero-filled pixels.
bool write_closing_native_snapshot() {
    const std::string target = ps2::os::env("PS2_NATIVE_SNAPSHOT");
    if (target.empty()) return true;
    std::uint32_t width = 0, height = 0;
    std::string error;
    bool ok = false;
    try {
        ok = native_snapshot::capture(target, ps2::display_frame, error, width, height);
    } catch (const std::exception &e) { error = e.what(); }
    if (ok) std::fprintf(stderr, "[native-snapshot] wrote P6 %ux%u from native display_frame: %s\n", width, height, target.c_str());
    else std::fprintf(stderr, "[native-snapshot] ERROR: %s; target=%s\n", error.c_str(), target.c_str());
    return ok;
}

ps2::at1_native_music::ClockSnapshot music_trace_pipe_clock() noexcept {
    ps2::at1_native_music::ClockSnapshot result{};
    ps2sound::PipeStats pipe{};
    if (!g_pipe || !g_pipe->try_stats(pipe)) return result;
    // Keep JSON integer-only, finite and bounded. The diagnostic position can
    // jump on flush/WSOLA; it must not be treated as a cue's consumed samples.
    if (!std::isfinite(pipe.consumed) || pipe.consumed < 0.0 ||
        pipe.consumed >= 18446744073709551616.0) return result;
    result.pipe_valid = true;
    result.accepted_frames = pipe.pushed;
    result.dropped_frames = pipe.dropped;
    result.played_frames = pipe.played;
    result.silence_frames = pipe.silence;
    result.dry_events = pipe.dry;
    result.source_position_frames = static_cast<std::uint64_t>(pipe.consumed);
    return result;
}

bool open_window(bool fullscreen) {
    int cursor_scale=0, present_fps=60;
    if (!at1_host_input::Cursor::parse_scale(std::getenv("PS2_CURSOR_SCALE"),cursor_scale)) {
        std::fprintf(stderr,"[cursor] PS2_CURSOR_SCALE must be auto, 100, 150 or 200\n");
        return false;
    }
    if (!host_presentation::parse_limit(std::getenv("PS2_PRESENT_FPS"),present_fps)) {
        std::fprintf(stderr,"[present] PS2_PRESENT_FPS must be a decimal integer in 0..2147483647 (0 = unlimited presentation)\n");
        return false;
    }
    g_cursor.set_scale(cursor_scale);
    host_presentation::boundary.configure(present_fps);
    std::fprintf(stderr,"[present] maximum %d FPS (0 = unlimited); independent of EE/audio pacing and PS2_NO_LIMIT\n",present_fps);
    ps2::native_video::Initial video;
    if (const char *error = ps2::native_video::initial(std::getenv("PS2_WINDOW_WIDTH"), std::getenv("PS2_WINDOW_HEIGHT"),
            std::getenv("PS2_FULLSCREEN"), ps2::g_options.widescreen, fullscreen, video)) {
        std::fprintf(stderr, "[video] %s\n", error);
        return false;
    }
    fullscreen = video.fullscreen;
    g_settings.current.width=video.width;g_settings.current.height=video.height;g_settings.current.fullscreen=fullscreen;
    g_settings.current.widescreen=ps2::g_options.widescreen;
    g_settings.current.language=at1_player_settings::language(ps2::os::env("PS2_PLAYER_LANGUAGE"));
    g_settings.russian_available=ps2::os::env("PS2_PLAYER_RU_AVAILABLE")=="1";
    g_settings.current.wall_textures = at1_player_settings::wall_textures(ps2::os::env("PS2_PLAYER_WALL_TEXTURES"));
    g_settings.current.soundtrack = at1_player_settings::soundtrack(ps2::os::env("PS2_PLAYER_SOUNDTRACK"));
    g_settings.current.fps=present_fps;g_settings.current.cursor=cursor_scale;
    g_settings.current.interpolation_hz=host_presentation::interpolation_hz();
    g_settings.current.audio_mode=ps2::os::env("PS2_AUDIO_STRETCH")=="0"?1:0;
    g_settings.current.audio_device=ps2::os::env("PS2_AUDIO_DEVICE");
    try{at1_player_settings::valid_audio_device(g_settings.current.audio_device);g_settings.current.audio_device_known=true;}catch(...){g_settings.current.audio_device_known=false;}
    g_settings.current.audio_background=ps2::os::env("PS2_AUDIO_BACKGROUND")=="mute"?1:0;
    g_settings.current.audio_buffer=1024;
    for(const int frames:at1_player_settings::audio_buffers)
        if(ps2::os::env("PS2_AUDIO_BUFFER")==std::to_string(frames))g_settings.current.audio_buffer=frames;
    const auto mode=ps2::os::env("PS2_PRESENT_MODE");
    const auto found_mode=std::find(at1_player_settings::presentation_modes.begin(),at1_player_settings::presentation_modes.end(),mode);
    g_settings.current.present_mode=found_mode==at1_player_settings::presentation_modes.end()?0:int(found_mode-at1_player_settings::presentation_modes.begin());
    int latency=0;
    if(const char* value=std::getenv("PS2_FRAME_LATENCY"))if(!host_presentation::parse_limit(value,latency)||latency>8)latency=0;
    g_settings.current.frame_latency=latency;
    try {
        const auto handoff=ps2::os::env("PS2_PLAYER_SETTINGS");
        if(!handoff.empty()) {
            const auto path=ps2::os::path(handoff).lexically_normal();
            const auto expected=(ps2::os::path(ps2::g_options.game_dir)/"player-settings.ini").lexically_normal();
            at1_player_settings::require(path.is_absolute()&&path==expected,"settings handoff must be game-dir/player-settings.ini");
            at1_player_settings::no_reparse(path);g_settings.path=path;
            g_settings.expected=at1_player_settings::read_player(path);
            // Show what is persisted, not an ephemeral CLI override from this run.
            if(const auto i=g_settings.expected.find("textures");i!=g_settings.expected.end())g_settings.current.texture_pack=i->second;
            if(const auto i=g_settings.expected.find("music_pack");i!=g_settings.expected.end())g_settings.current.music_pack=i->second;
        }
    }catch(const std::exception &e){std::fprintf(stderr,"[settings] %s\n",e.what());return false;}
    if (!g_settings.path.empty()) load_pc_settings_text(g_settings.path);

    const std::string script = ps2::os::env("PS2_PAD_SCRIPT"), pad_log = ps2::os::env("PS2_PAD_LOG"), no_beep = ps2::os::env("PS2_NO_BEEP");
    g_beep_on = no_beep.empty() || no_beep == "0";
    g_pad_log = !pad_log.empty() && pad_log != "0";
    if (!script.empty()) SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER) != 0) {
        std::fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return false;
    }
    // button layouts for pads SDL does not know by itself: a gamecontrollerdb.txt next to ps2run (SDL_GAMECONTROLLERCONFIG_FILE
    // and SDL_GAMECONTROLLERCONFIG work too)
    if (char *base = SDL_GetBasePath()) {
        const std::string db = std::string(base) + "gamecontrollerdb.txt";
        SDL_free(base);
        if (SDL_RWops *file = SDL_RWFromFile(db.c_str(), "rb")) std::fprintf(stderr, "[pad] %d button layouts from %s\n", SDL_GameControllerAddMappingsFromRW(file, 1), db.c_str());
    }
    if (!script.empty()) load_pad_script(script);
    g_keys_path = ps2::os::env("PS2_KEYS");
    if (g_keys_path.empty()) g_keys_path = ps2::quick_folder("keys.ini");  // next to the memory card, like the quick saves
    if (const std::string word = ps2::os::env("PS2_LOOK"); !word.empty()) {
        for (int i = 0; i < keymap::kLookCount; ++i)
            if (word == keymap::look_word(i) || word == std::to_string(i)) g_look = i, g_look_forced = true;
        if (!g_look_forced) std::fprintf(stderr, "[video] PS2_LOOK=%s is not crisp, crisp_edges, soft, soft_edges, sharp, sharp_edges or 0 to 5, ignored\n", word.c_str());
    }
    load_keys();
    // Resolution is expressed in physical output pixels for every launch.
    if (ps2::os::env("PS2_RENDER_PERCENT").empty()) ps2::os::set_env("PS2_RENDER_PERCENT", "100");
    if (!ps2::native_video::render_percent(std::getenv("PS2_RENDER_PERCENT"),g_settings.current.render_percent) ||
        !g_settings.current.render_percent) {
        std::fprintf(stderr,"[video] PS2_RENDER_PERCENT must be 50, 75, 100, 125, 150 or 200\n");return false;
    }
    g_settings.draft=g_settings.current;g_live_video=g_settings.current;
    // the 2D art filter the same way: PS2_SHARP_2D, else the 'sharp_2d' line of keys.ini, else sharp (gpu.cpp reads it at its start)
    g_sharp_locked = !ps2::os::env("PS2_SHARP_2D").empty();
    if (!g_sharp_locked && g_keys.sharp_2d >= 0) ps2::os::set_env("PS2_SHARP_2D", std::to_string(g_keys.sharp_2d));
    g_sharp_now = ps2::os::env("PS2_SHARP_2D").empty() ? 1 : std::clamp(std::atoi(ps2::os::env("PS2_SHARP_2D").c_str()), 0, 2);
    g_sharp_next = g_sharp_locked ? g_sharp_now : (g_keys.sharp_2d >= 0 ? g_keys.sharp_2d : g_sharp_now);
    Uint32 flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI | (fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0u);
#ifdef __APPLE__
    flags |= SDL_WINDOW_METAL;
#endif
    g_game_title = ps2::os::env("PS2_WINDOW_TITLE");
    const std::string initial_title = g_game_title.empty() ? g_speed_title : g_game_title + "   |   " + g_speed_title;
    g_window = SDL_CreateWindow(initial_title.c_str(), SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, video.width, video.height, flags);
    if (!g_window) {
        std::fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return false;
    }
    int actual_w = 0, actual_h = 0, pixels_w = 0, pixels_h = 0;
    SDL_GetWindowSize(g_window, &actual_w, &actual_h);
    SDL_GetWindowSizeInPixels(g_window, &pixels_w, &pixels_h);
    const auto raster=std::to_string(g_settings.current.render_percent)+"% of fitted output";
    std::fprintf(stderr, "[video] requested SDL client %dx%d; actual client %dx%d, drawable %dx%d; %s; raster request %s\n",
                 video.width, video.height, actual_w, actual_h, pixels_w, pixels_h,
                 fullscreen ? "borderless desktop fullscreen (desktop mode, not a mode switch)" : "windowed", raster.c_str());
    if (!fullscreen && (actual_w != video.width || actual_h != video.height)) {
        std::fprintf(stderr, "[video] WARNING: OS/SDL changed requested client size; use actual drawable dimensions, not the preset label\n");
        g_settings.current.width=actual_w;g_settings.current.height=actual_h;
        g_settings.draft=g_settings.current;g_live_video=g_settings.current;
    }
    g_settings.boot=g_settings.current;
    SDL_ShowWindow(g_window);
    SDL_RaiseWindow(g_window);
    g_desktop.bind(g_window);
    if (char *base = SDL_GetBasePath()) {
        if (!g_cursor.load(std::string(base) + "assets/cursors"))
            std::fprintf(stderr, "[cursor] incomplete native cursor assets; SDL arrow fallback\n");
        #ifdef _WIN32
        std::string error;
        bool ready = false;
        try {
            const auto root = ps2::os::path(base);
            const auto catalog = ::at1::font_profiles::load(root);
            const auto font = catalog.find({})->config<ps2::at1_text::NativeFontConfig>(root);
            ready = quickmenu::configure_font([&](char32_t ch,quickmenu::Glyph &glyph) {
                ps2::at1_text::NativeGlyphMetrics metrics;
                const bool ok = ps2::at1_text::font_backend::rasterize(ch,font,glyph.tile,error,&metrics,1);
                glyph.advance = metrics.advance; return ok;
            });
        } catch (const std::exception &e) {
            error = e.what();
            quickmenu::configure_font([](char32_t, quickmenu::Glyph &) { return false; });
        }
        if(!ready)std::fprintf(stderr,"[settings] private RU font unavailable; English bitmap fallback: %s\n",error.c_str());
#endif
        SDL_free(base);
    }
#ifdef _WIN32
    SDL_SysWMinfo wm_info;
    SDL_VERSION(&wm_info.version);
    if (SDL_GetWindowWMInfo(g_window, &wm_info) && wm_info.subsystem == SDL_SYSWM_WINDOWS) {
        ShowWindow(static_cast<HWND>(wm_info.info.win.window), SW_SHOWNORMAL);
        SetForegroundWindow(static_cast<HWND>(wm_info.info.win.window));
    }
#endif
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");
    // The pipe/sink stay alive while a device is absent. A recovered callback
    // atomically flushes stale queued audio, never replaying an old scene.
    static ps2sound::PipeConfig config;
    const std::string stretch = ps2::os::env("PS2_AUDIO_STRETCH"), stretch_max = ps2::os::env("PS2_AUDIO_STRETCH_MAX");
    config.stretch = stretch != "0";
    // Compatibility trim for an explicitly configured final output level.
    // The game owns BGM/SE; the PC preview never reads or writes this trim.
    int output_trim=100;
    if (const auto volume=ps2::os::env("PS2_MASTER_VOLUME"); !volume.empty()) try {
        const auto env=at1_player_settings::audio_environment(at1_player_settings::Settings{{"master_volume",volume}});
        output_trim=std::stoi(env.at("PS2_MASTER_VOLUME"));
    } catch(...) {} // invalid direct-run environment retains unity
    config.master_volume=output_trim;
    if (const double limit = std::atof(stretch_max.c_str()); limit >= 1.5 && limit <= 20.0) config.max_ratio = limit;
    static ps2sound::SoundPipe pipe(config);
    g_pipe = &pipe;
    const std::string dump = ps2::os::env("PS2_AUDIO_DUMP");
    if (!dump.empty() && g_dump.open(dump)) {
        g_pipe->device_tap.on = true;
        std::fprintf(stderr, "[audio] writing PCM before output trim and mute to %s\n", dump.c_str());
    }
    const std::string heard = ps2::os::env("PS2_AUDIO_HEARD");
    if (!heard.empty() && g_heard.open(heard)) {
        g_pipe->heard_tap.on = true;
        std::fprintf(stderr, "[audio] writing callback PCM after output trim and mute to %s\n", heard.c_str());
    }
    std::fprintf(stderr, "[audio] %s\n", config.stretch ? "when the game runs slower than real time its sound is played slower, with the same pitch (PS2_AUDIO_STRETCH=0 switches that off)"
                                                      : "stretching is off: the sound is played as it comes, with silence where the game was too slow");
    ps2::set_audio_sink(queue_audio);
    ps2::set_audio_discontinuity_sink([] {
        if(g_pipe)g_pipe->flush();
        g_beep_request.store(-1);
    });
    g_pipe->request_volume(config.master_volume);
    g_audio_ops.buffer_frames=static_cast<std::uint16_t>(g_settings.current.audio_buffer);
    g_audio_ops.requested_name=ps2::os::env("PS2_AUDIO_DEVICE");
    g_pipe->request_muted(g_live_video.audio_background==1&&!g_desktop.focused());
    start_audio_output();
    open_available_pads();
    g_cursor.update(g_window); // keyboard-only startup creates no mouse intent
    g_notice_text = kStartNotice;
    std::fprintf(stderr, "[menu] the quick menu: F1%s on the keyboard, hold Select then press Start (or Guide) on a controller\n",
                 g_keys.inputs[keymap::Menu].empty() ? "" : (" or " + keymap::input_name(g_keys.inputs[keymap::Menu][0])).c_str());
    g_notice_until = SDL_GetTicks() + 30000;
    refresh_title();
    refresh_cursor();
    reset_system_settings();
    ps2::at1_system_menu::host_publish(system_settings_view());
    return true;
}

#ifdef __linux__
// A window run whose game stops (no new frame) used to stay silent: the owner closed the window, nothing answered, the compositor's
// "not responding" window killed the process, and the log ended without a word about where the threads were. This watches the frame
// counter; after kWatchdogSeconds without a new frame it writes one line and the stack of every thread (each thread is sent SIGUSR2 and
// writes its own, which is what the unwinder needs), once per stall. Nothing here touches the game.
namespace {
constexpr int kWatchdogSeconds = 10;
std::atomic<int> g_stack_done{0};

void write_number(long long value) {
    char digits[24];
    int n = 0;
    unsigned long long v = value < 0 ? 0ull : static_cast<unsigned long long>(value);
    do digits[n++] = static_cast<char>('0' + v % 10);
    while ((v /= 10) && n < 23);
    char text[24];
    for (int i = 0; i < n; ++i) text[i] = digits[n - 1 - i];
    ssize_t ignored = write(2, text, static_cast<std::size_t>(n));
    (void)ignored;
}

void on_stack_request(int) {
    const int saved = errno;
    char name[32] = {};
    prctl(PR_GET_NAME, name, 0, 0, 0);
    ssize_t ignored = write(2, "[watchdog] thread ", 18);
    write_number(syscall(SYS_gettid));
    ignored = write(2, " (", 2);
    ignored = write(2, name, std::strlen(name));
    ignored = write(2, "):\n", 3);
    (void)ignored;
#ifdef __GLIBC__
    void *frames[48];
    const int count = backtrace(frames, 48);
    backtrace_symbols_fd(frames, count, 2);
#endif
    g_stack_done.fetch_add(1);
    errno = saved;
}

void report_threads(std::uint64_t frame, int stalled_seconds) {
    std::fprintf(stderr, "[watchdog] no new frame for %d s (stuck at frame %llu); the stack of every thread, as addresses in ps2run (addr2line -f -C -e ps2run <address>):\n", stalled_seconds,
                 static_cast<unsigned long long>(frame));
    {
        const ps2::hitch::PresentStage &stage = ps2::hitch::present_stage();
        const char *where = stage.name.load(std::memory_order_acquire);
        if (where)
            std::fprintf(stderr, "[watchdog] the window thread has been in \"%s\" for %.1f s\n", where,
                         static_cast<double>(ps2::hitch::now_ns() - stage.since_ns.load(std::memory_order_relaxed)) / 1e9);
        else
            std::fprintf(stderr, "[watchdog] the window thread is not in the hand-over of a picture to the screen\n");
        const char *loop = g_window_stage.load(std::memory_order_acquire);
        if (loop)
            std::fprintf(stderr, "[watchdog] the window thread's loop has been in \"%s\" for %.1f s\n", loop,
                         static_cast<double>(ps2::hitch::now_ns() - g_window_stage_since_ns.load(std::memory_order_relaxed)) / 1e9);
        if (g_card.state.load() == 1) std::fprintf(stderr, "[watchdog] the key card is open (its box runs on a thread of its own)\n");
    }
    std::fflush(stderr);
    const pid_t self = getpid();
    std::error_code error;
    for (const auto &entry : std::filesystem::directory_iterator("/proc/self/task", error)) {
        const long tid = std::strtol(entry.path().filename().string().c_str(), nullptr, 10);
        if (tid <= 0 || tid == syscall(SYS_gettid)) continue;
        const int before = g_stack_done.load();
        if (syscall(SYS_tgkill, self, tid, SIGUSR2) != 0) continue;
        for (int waited = 0; g_stack_done.load() == before && waited < 500; ++waited) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        if (g_stack_done.load() == before) std::fprintf(stderr, "[watchdog] thread %ld did not answer in 1 s (blocked inside the kernel)\n", tid);
    }
}

void watchdog() {
    ps2::crash::enter_thread(ps2::crash::Thread::Watchdog);
    std::signal(SIGUSR2, on_stack_request);
#ifdef __GLIBC__
    void *warm[2];
    backtrace(warm, 2);  // loads the unwinder now, not inside the handler
#endif
    std::uint64_t seen = ps2::frames_run();
    auto since = std::chrono::steady_clock::now();
    bool reported = false;
    for (;;) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        const std::uint64_t frame = ps2::frames_run();
        const auto now = std::chrono::steady_clock::now();
        const int stalled = static_cast<int>(std::chrono::duration_cast<std::chrono::seconds>(now - since).count());
        if (g_menu_hold.load()) since = now;  // the game waits for the quick menu: no stall
        if (frame != seen) {
            if (reported) std::fprintf(stderr, "[watchdog] the game runs again at frame %llu after %d s\n", static_cast<unsigned long long>(frame), stalled);
            seen = frame;
            since = now;
            reported = false;
        } else if (!reported && stalled >= kWatchdogSeconds) {
            reported = true;
            report_threads(frame, stalled);
        }
    }
}
}  // namespace
#endif

static void report_presentation_statistics() {
    // Explicit opt-in diagnostic, written once after EE completion. It contains
    // owned scene metadata, not textures, music or an interpolated-frame claim.
    const auto scene_path=ps2::os::env("PS2_SCENE_CAPTURE");
    if(!scene_path.empty()) {
        auto *file=ps2::os::open(scene_path,"wx"); // never replace an existing file
        bool ok=file && ps2::at1_scene_capture::write_report(file);
        if(file && std::fclose(file))ok=false;
        std::fprintf(stderr,"[scene-capture] %s; original raster fallback, interpolation disabled\n",ok?"observation saved":"cannot save new observation file");
    }
    const auto s = host_presentation::boundary.snapshot();
    std::fprintf(stderr, "[window-stats] ee=%llu presents=%llu failed=%llu capped=%llu intervals=%llu interval_total_ms=%.3f p95_ms=%.3f max_ms=%.3f median_ms=%.3f p99_ms=%.3f recent_intervals=%zu\n",
                 static_cast<unsigned long long>(s.ee), static_cast<unsigned long long>(s.presents),
                 static_cast<unsigned long long>(s.failed), static_cast<unsigned long long>(s.capped),
                 static_cast<unsigned long long>(s.intervals), s.interval_ms, s.p95_ms, s.max_ms,
                 s.median_ms, s.p99_ms, s.recent_intervals);
    if (s.deadline_samples)
        std::fprintf(stderr, "[present-deadline] recent_slots=%zu late_p95_ms=%.3f late_p99_ms=%.3f resyncs=%llu\n",
                     s.deadline_samples, s.deadline_p95_ms, s.deadline_p99_ms,
                     static_cast<unsigned long long>(s.deadline_resyncs));
}

static void report_presentation_settings(bool motion_session) {
    const int display=g_window ? SDL_GetWindowDisplayIndex(g_window) : -1;
    SDL_DisplayMode display_mode{};
    const int display_hz=display>=0 && SDL_GetCurrentDisplayMode(display,&display_mode)==0 ? display_mode.refresh_rate : 0;
    const int requested_motion=host_presentation::interpolation_hz();
    std::fprintf(stderr,"[present-settings] requested_cap=%d requested_motion_hz=%d motion_grid_hz=%d desktop_mode_hz=%d\n",
        g_live_video.fps,requested_motion,motion_session ? host_presentation::boundary.effective_motion_rate(requested_motion) : 0,
        display_hz);
}

int run_window(const std::function<int()> &emulate) {
#if defined(_WIN32) && defined(PS2_PROFILE)
    register_at1_render_trace_target();
#endif
    if (!g_frame_log.start()) return 1;
    struct CloseTimingLog { ~CloseTimingLog() { g_frame_log.finish(); } } close_timing_log;
    ps2::at1_scene_capture::configure(!ps2::os::env("PS2_SCENE_CAPTURE").empty(),ps2::frames_run);
    const bool want_native_snapshot = !ps2::os::env("PS2_NATIVE_SNAPSHOT").empty();
    const bool want_present_capture = !ps2::os::env("PS2_PRESENT_CAPTURE_FRAMES").empty();
    const bool drain_diagnostic_sources = want_native_snapshot || want_present_capture ||
        !ps2::os::env("PS2_GPU_SCENE_AUDIT").empty();
#ifdef _WIN32
    at1::wsl_code_prewarm::DuringShaderInit code_prewarm;
#endif
    g_gpu_present = attach_gpu();
    if (!g_gpu_present) {
        std::fprintf(stderr, "[video] cannot attach the required native GPU drawable\n");
        return 1;
    }
    ps2::init_graphics(); // idempotent after native window attachment
#ifdef _WIN32
    code_prewarm.finish();
#endif
    std::fprintf(stderr, "[window] presenting through the native HAL renderer\n");
    const bool threads = !std::getenv("PS2_ONE_THREAD") && !std::getenv("PS2_TIME") && ps2::g_options.frames_dir.empty();
#ifdef PS2_GPU
    g_scheduled_gpu = threads;
    ps2::renderer::gpu::set_scheduled_presentation(g_scheduled_gpu,ps2::wake_render_thread);
#endif
    std::fprintf(stderr, "[present] scheduling=%s; repeats are native presents, not new game pictures\n",
                 g_scheduled_gpu ? "independent WebGPU deadline" : "source-bound capture");
    if (!threads) {
        report_presentation_settings(false);
        ps2::g_options.on_vblank = on_vblank;
        int result = emulate();
        if (!write_closing_native_snapshot() && result == 0) result = 1;
        finish_audio();
#if defined(_WIN32) && defined(PS2_GPU)
        if (result == 0) ps2::renderer::gpu::save_vulkan_pipeline_cache();
#endif
        report_presentation_statistics();
        if(ps2::tail_trace::defer_slow_steps()) ps2::tail_trace::slow_journal().finish(stderr);
        host_presentation::finish_source_ack_route();
#ifdef __APPLE__
        destroy_metal_view();
#endif
        return result;
    }
    // Keep presentation on the simulation edge. On Windows, the renderer
    // can prepare that source while the simulation waits for the same edge.
    // Unpaced, device-clock and exact diagnostic paths never defer a source.
    const bool align_source_clock = g_scheduled_gpu && !drain_diagnostic_sources && !no_limit() && !audio_paced();
    const bool motion_session = align_source_clock && ps2::os::env("PS2_SCENE_CAPTURE").empty();
    [[maybe_unused]] const unsigned motion_playout_ticks = ps2::os::env("AT1_MOTION_TWO_TICKS_QA")=="1"
        ? 2 : host_presentation::max_motion_playout_ticks;
#ifdef _WIN32
    const bool prepare_source_early = align_source_clock;
#else
    constexpr bool prepare_source_early = false;
#endif
    if (prepare_source_early) std::fputs("[pace] preparing source images before their display edge\n",stderr);
    ps2::g_options.on_vblank = [align_source_clock, stage_on_edge=prepare_source_early] {
        host_presentation::boundary.ee_vblank();
        const auto pace_begin = WaitLog::Clock::now();
        const auto epoch = host_presentation::source_edge.timing_epoch();
        const bool staged = stage_on_edge || epoch;
        if (align_source_clock && !staged) pace();
        const auto source = staged ? ps2::frames_run() : 0;
        if (source) host_presentation::source_edge.defer(source);
        auto t0 = WaitLog::Clock::now(), t1 = t0;
        const TimedSourcePost post{source, epoch, t0, t1};
        if (source && epoch) pace(&post);
        else {
            post.post();
            if (!align_source_clock || staged) pace();
        }
        const double sound_ms = align_source_clock && !staged
            ? std::chrono::duration<double, std::milli>(t0 - pace_begin).count() : WaitLog::ms(t1);
        const bool released = host_presentation::source_edge.release(source);
        const bool trace_edge = released && ps2::tail_trace::includes(source);
        const auto released_at = trace_edge ? WaitLog::Clock::now() : WaitLog::Clock::time_point{};
        if (released) ps2::wake_render_thread();
        if (ps2::tail_trace::range().first) {
            const auto frame=ps2::frames_run();
            if (ps2::tail_trace::includes(frame)) ps2::tail_trace::event("ee-vblank",frame,0,0,t0,t1);
            // End at gate release, not the window's later wake or native ACK.
            if (trace_edge) ps2::tail_trace::event("ee-source-edge",source,0,0,t1,released_at);
        }
        hold_for_menu();
        if (ps2::hitch_history::enabled())
            ps2::hitch_history::observe(ps2::hitch_history::Counter::ee, ps2::frames_run());
        if (ps2::hitch::on()) {  // PS2_HITCH_LOG=<ms>: a frame of the emulation thread that took long, and what it waited for (docs/hitches.md)
            static auto last = WaitLog::Clock::now();
            static double last_cpu = ps2::hitch::thread_cpu_ms();
            const auto now = WaitLog::Clock::now();
            const double frame_ms = std::chrono::duration<double, std::milli>(now - last).count(), cpu = ps2::hitch::thread_cpu_ms();
            if (frame_ms > ps2::hitch::threshold_ms())
                std::fprintf(stderr, "[hitch] frame %llu took %.1f ms: waited for the window thread %.1f ms, for the sound %.1f ms; the emulation thread itself used %.1f ms of CPU; sound queued %.0f ms\n",
                             static_cast<unsigned long long>(ps2::frames_run()), frame_ms, std::chrono::duration<double, std::milli>(t1 - t0).count(), sound_ms, cpu - last_cpu, queued_ms());
            last = now;
            last_cpu = cpu;
        }
        if (g_frame_log.file)
            g_frame_log.frame(std::chrono::duration<double, std::milli>(t1 - t0).count(), sound_ms, queued_ms());
        if (g_waits.on) {
            g_waits.post += std::chrono::duration<double, std::milli>(t1 - t0).count();
            g_waits.sound += sound_ms;
            g_waits.emulation_frame();
        }
    };
    report_presentation_settings(motion_session);
    const bool trace_slow = g_scheduled_gpu && ps2::os::env("AT1_HOST_PRESENT_TAIL") == "1";
    const bool trace_window = g_scheduled_gpu && (trace_slow || ps2::tail_trace::range().first);
    const bool hitch_history = ps2::hitch_history::enabled();
    std::unique_ptr<ps2::tail_trace::WindowPresentTrace> present_trace;
    if (trace_window) present_trace = std::make_unique<ps2::tail_trace::WindowPresentTrace>();
    ps2::start_render_thread();
#ifdef __linux__
    if (!std::getenv("PS2_NO_WATCHDOG")) std::thread(watchdog).detach();
#endif
    std::atomic<bool> done{false};
    int result = 0;
    ps2::host::BigStackThread emulation([&] {
        result = emulate();
        if (want_native_snapshot) ps2::post_present();
        ps2::publish_render_work();
        done.store(true);
        ps2::wake_render_thread();
    });
    const std::function<void(const std::uint32_t *, std::uint32_t, std::uint32_t)> no_readback;
    for (;;) try {
        const auto observed_wake=ps2::render_wake_ticket();
        if (done.load()) break;
        const auto prior_marker = trace_window || hitch_history ? ps2::picture_frame() : 0;
        const bool trace_prior = trace_window && ps2::tail_trace::includes(prior_marker);
        const auto poll_begin = trace_slow || trace_prior ? WaitLog::Clock::now() : WaitLog::Clock::time_point{};
        {
            const ps2::hitch_history::Scope activity("window-poll", "window", prior_marker, observed_wake, 0,
                                                     std::chrono::milliseconds(1));
            if (ps2::hitch::on()) {  // PS2_HITCH_LOG=<ms>: the window's own event handling
                const auto p0 = WaitLog::Clock::now();
                poll();
                const double p_ms = WaitLog::ms(p0);
                if (p_ms > ps2::hitch::threshold_ms() / 3) std::fprintf(stderr, "[hitch] window event polling took %.1f ms (around frame %llu)\n", p_ms, static_cast<unsigned long long>(ps2::frames_run()));
            } else {
                poll();
            }
        }
        window_stage("drawing the pictures of the emulation (render_pending)");
        const auto t0 = WaitLog::Clock::now();
        if (poll_begin != WaitLog::Clock::time_point{} && t0 - poll_begin >= std::chrono::milliseconds(trace_prior ? 1 : 3))
            present_trace->record("window-poll",prior_marker,observed_wake,ps2::render_wake_ticket(),poll_begin,t0);
        // The source queue normally advances while the cap is closed. Explicit
        // exact-frame diagnostics keep their selected source until presentation;
        // host polling continues and all waits remain bounded by the deadline.
        // A short queue budget near the deadline prevents a continuous producer
        // from starving the native presenter. No EE/audio pacing moves here.
        double budget = 8.0;
#ifdef PS2_GPU
        if (g_scheduled_gpu) {
            const bool visible = g_window && !(SDL_GetWindowFlags(g_window)&(SDL_WINDOW_MINIMIZED|SDL_WINDOW_HIDDEN));
            const auto requested_motion=host_presentation::interpolation_hz();
            const auto hz=host_presentation::boundary.effective_motion_rate(requested_motion);
            const bool timing = motion_session && visible && !g_menu.is_open() && !g_overlay_on &&
                                !g_menu_redraw && ps2::renderer::gpu::has_surface();
            const auto source_hz=host_simulation::Clock::source_hz(ps2::g_options.pal);
            const bool clock_originals=timing && prepare_source_early && !requested_motion &&
                g_live_video.fps==int(source_hz);
            host_presentation::source_edge.configure_motion(timing ? hz : 0,clock_originals ? 0 : motion_playout_ticks,clock_originals);
            ps2::renderer::gpu::set_scheduled_surface_visible(visible);
        }
        // Once this source's simulation edge is open, try the already
        // prepared picture before starting a potentially long native render job.
        // A requested motion rate does not make an intermediate pose ready.
        if (g_scheduled_gpu && !drain_diagnostic_sources && !g_menu_redraw) {
            ps2::renderer::gpu::prepare_scheduled_source_drawable();
            if (ps2::renderer::gpu::scheduled_picture_available() && ps2::renderer::gpu::scheduled_picture_needs_present())
                service_gpu_presentation(false,trace_slow || trace_prior ? present_trace.get() : nullptr,true);
        }
        if (g_scheduled_gpu && (g_menu_redraw || (ps2::renderer::gpu::scheduled_picture_available() &&
                                                  ps2::renderer::gpu::scheduled_picture_needs_present()))) {
            const auto original_due=host_presentation::source_edge.original_clocked()
                ? ps2::renderer::gpu::scheduled_source_deadline() : host_presentation::Clock::time_point{};
            budget=original_due==host_presentation::Clock::time_point{}
                ? host_presentation::boundary.work_budget_ms(8.0)
                : std::clamp(std::chrono::duration<double,std::milli>(original_due-host_presentation::Clock::now()).count(),
                             0.25,8.0);
        } else if (g_scheduled_gpu && (host_presentation::source_edge.motion_hz() ||
                                     host_presentation::source_edge.original_clocked())) {
            service_midpoint_before_native(trace_slow || trace_prior ? present_trace.get() : nullptr);
            const auto now = host_presentation::Clock::now();
            const auto work = next_motion_work(now);
            const auto source = ps2::renderer::gpu::scheduled_source_deadline();
            if (source != host_presentation::Clock::time_point{})
                budget = std::clamp(std::chrono::duration<double,std::milli>(source-now).count(),0.25,budget);
            // Bound the queue slice by the next sealed pose. Ordinary frames
            // keep their budget when no optional slot is available.
            if (work.slot.ordinal) {
                budget = std::clamp(std::chrono::duration<double,std::milli>(work.wake-now).count(),0.25,budget);
            }
        }
        if (g_scheduled_gpu && !g_menu_redraw && !drain_diagnostic_sources) {
            const auto acquire=ps2::renderer::gpu::scheduled_source_acquire_wake();
            if (acquire!=host_presentation::Clock::time_point{}) {
                const auto now=host_presentation::Clock::now();
                if (acquire>now) budget=std::clamp(std::chrono::duration<double,std::milli>(acquire-now).count(),0.25,budget);
            }
        }
#endif
        const bool capture_held = capture_holds_source();
        const auto render_begin = trace_window ? WaitLog::Clock::now() : WaitLog::Clock::time_point{};
        const auto rendered = [&] {
            if (capture_held) return ps2::Rendered::idle;
            const ps2::hitch_history::Scope work("render-turn", "window", prior_marker, observed_wake, 0,
                                                std::chrono::milliseconds(1));
            return ps2::render_pending(true, no_readback, show_speed, budget);
        }();
        const bool idle = rendered == ps2::Rendered::idle;
        const auto marker = trace_window || hitch_history ? ps2::picture_frame() : 0;
        const bool trace_marker = trace_window && ps2::tail_trace::includes(marker);
        if (trace_slow || trace_marker) {
            const auto now = WaitLog::Clock::now();
            if ((trace_marker && rendered == ps2::Rendered::presented) ||
                now - render_begin >= std::chrono::milliseconds(trace_marker ? 1 : 6))
                present_trace->record("window-render",marker,prior_marker,static_cast<unsigned>(rendered),render_begin,now);
        }
        service_gpu_presentation(idle,trace_slow || trace_marker ? present_trace.get() : nullptr); // only repeat when idle
        const auto t1 = WaitLog::Clock::now();
        const bool held_marker=rendered==ps2::Rendered::source_turn;
        if (idle || held_marker) {
            window_stage("waiting for source work or the native presentation deadline");
            const ps2::hitch_history::Scope wait("window-wait", "window", marker, observed_wake, held_marker,
                                                std::chrono::milliseconds(1));
            const auto wait_begin = trace_slow || trace_marker ? WaitLog::Clock::now() : WaitLog::Clock::time_point{};
#ifdef PS2_GPU
            const bool timed=wait_for_original_deadline(held_marker,observed_wake);
#else
            constexpr bool timed=false;
#endif
            const char *wait_kind=timed ? "window-source-wait" : "window-yield";
            if (idle && !timed) {
                const int timeout = presentation_wait_timeout();
                if (timeout) {
                    wait_kind="window-wait";
                    // A populated ring cannot sleep on source work. Sleep only
                    // this short host slice while its capture barrier owns the fields.
                    if (capture_holds_source()) std::this_thread::sleep_for(std::chrono::milliseconds(timeout));
                    else ps2::wait_render_work(timeout,observed_wake);
                }
                else std::this_thread::yield();
            }
            if (wait_begin != WaitLog::Clock::time_point{}) {
                const auto now = WaitLog::Clock::now();
                const auto wake_after = ps2::render_wake_ticket();
                if (now - wait_begin >= std::chrono::milliseconds(trace_marker ? 1 : 8) ||
                    (trace_marker && wake_after != observed_wake))
                    present_trace->record(wait_kind,marker,observed_wake,wake_after,wait_begin,now);
            }
        }
        if (g_waits.on) {
            g_waits.working.store(g_waits.working.load() + std::chrono::duration<double, std::milli>(t1 - t0).count());
            if (idle) g_waits.idle.store(g_waits.idle.load() + WaitLog::ms(t1));
        }
    } catch (...) {
        // The EE can be blocked on a render acknowledgement. Report the
        // active exception before unwinding would join that waiting thread.
        std::terminate();
    }
    emulation.join();
    if (drain_diagnostic_sources) {
        // The EE may finish before the render owner consumes its last source.
        // Drain queued sources for the audit/captures without fabricating a
        // source or waiting for a frame that the game did not produce.
        for (;;) {
            poll();
            const auto state = capture_holds_source() ? ps2::Rendered::busy :
                ps2::render_pending(true, no_readback, {}, 1000.0);
            service_gpu_presentation();
            const bool capture_held = capture_holds_source();
            if (state == ps2::Rendered::idle && !capture_held) break;
            if (capture_held) {
                const int timeout = presentation_wait_timeout();
                if (timeout) std::this_thread::sleep_for(std::chrono::milliseconds(timeout));
                else std::this_thread::yield();
            }
        }
    }
    // Read the native display while the scene still owns its selected surface.
    if (!write_closing_native_snapshot() && result == 0) result = 1;
#ifdef PS2_GPU
    if (g_scheduled_gpu) ps2::renderer::gpu::set_scheduled_presentation(false); // drain before stats/SDL teardown
    ps2::renderer::gpu::finish_motion_output();
#endif
    ps2::report_render_statistics();

    ps2::flush_memory_card();
    finish_audio();
#if defined(_WIN32) && defined(PS2_GPU)
    if (result == 0) ps2::renderer::gpu::save_vulkan_pipeline_cache();
#endif
    report_presentation_statistics();
#ifdef __APPLE__
    destroy_metal_view();
#endif
    g_cursor.release();
    if (g_card.state.load() == 0) SDL_Quit();  // a key card still open is on a thread inside SDL: the program ends without taking SDL down under it
    ps2::tail_trace::finish_events(stderr);
    if (present_trace) present_trace->finish(stderr);
    if(ps2::tail_trace::defer_slow_steps()) ps2::tail_trace::slow_journal().finish(stderr);
    ps2::hitch_history::write(stderr);
    host_presentation::finish_source_ack_route();
    if (ps2::g_options.on_exit) ps2::g_options.on_exit();  // the host's log copy hands over the last lines before the process ends
    g_frame_log.finish();  // _Exit bypasses the guard in threaded player builds.
    std::fflush(nullptr);
#if defined(_WIN32) && defined(AT1_EMBEDDED_PLAYER)
    port::complete_embedded_window(result);
#endif
    std::_Exit(result);
}
