// The runner inserts the production window event routing, binding capture and
// poll_port below. SDL's actual virtual device queues both edges before the
// host drains them, so its GetButton snapshot is already neutral at dispatch.
#include "input_response_qpc.hpp"
#include "at1_host_input.hpp"
#include "at1_settings_types.hpp"
#include "window/controller_ports.hpp"
#include "input_dispatcher.hpp"
#include <cassert>
#include <cstdio>
#include <string>

/*BUTTON_ENUM*/
namespace ps2 {
std::uint64_t frame = 1;
std::uint16_t delivered[2]{};
at1::input::Timeline<> input;
std::uint64_t latched=0;
void submit_native_input(at1::input::Event e){input.submit(e);}
void revoke_native_input(at1::input::Source s,int p){input.revoke(s,unsigned(p));}
PadSample analog[2]{};
void reset_native_input() {
    input.reset_all();
    latched = 0;
    for (auto &pad : analog) pad = PadSample{.connected = pad.connected};
}
bool native_input_replaying(){return false;}
void latch(){
 if(latched==frame)return;
 latched=frame;const auto value=input.latch();
 for(unsigned p=0;p<2;++p)delivered[p]=value.buttons(p);
}
std::uint64_t frames_run() { return frame; }
std::uint16_t pad_rumble(int) { return 0; }
void publish_pad(int port, const PadSample &state) { analog[port] = state; }
namespace at1_input_prompts { Device selected=Device::keyboard_mouse;void accepted_input(Device device){selected=device;} }
}
host_input::ControllerButtons g_pad_buttons[2];
std::uint16_t g_pad_triggers[2]{};
at1_host_input::InputDispatcher g_input_dispatcher;
at1_host_input::PortGate g_port_gate[2],g_connection_gate[2];
at1_host_input::Activity g_input_activity;
SDL_GameController *g_pads[2]{};
SDL_Window *g_window = nullptr;
bool g_pad_log = false, g_player_access = false;
int g_controls_capture = -1;
using ps2::at1_system_menu::Section;
Section g_settings_section=Section::controls;
bool g_system_settings=true;
using at1::settings::StatusCode;
at1::settings::StatusMessage g_controls_note;
std::string g_script, g_note_text;
bool scripted_pads() { return !g_script.empty(); }
struct {
    bool focus = true;
    bool focused() const { return focus; }
    void suppress() {assert(false);} // no capture-owner loss in these connection cases
    bool owns(const SDL_Event &) const { return true; }
} g_desktop;
// Compile the real native-capture admission guard. Binding edits and file
// writes remain a boundary after admission, outside this connection test.
/*BINDING_HELPERS*/
/*CONTROLS_ADMISSION*/
void window_pixels(int &w, int &h) { w=960; h=720; }
std::uint8_t keyboard_lx=128;
void read_keyboard(std::uint16_t &, std::uint8_t &lx, std::uint8_t &, std::uint8_t &, std::uint8_t &) {lx=keyboard_lx;}
void rumble(int) {}
std::uint8_t axis(SDL_GameController *pad, SDL_GameControllerAxis a) {
    return host_input::raw_axis(SDL_GameControllerGetAxis(pad,a));
}

/*ACTION_DRAIN*/
/*CONTROLLER_CONNECTION*/
/*CONTROLLER_EVENT*/
/*POLL_PORT*/
void poll_port(int port){poll_port_production(port);drain_native_actions();ps2::latch();}

int drain() {
    SDL_Event e;
    int edges = 0;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_CONTROLLERBUTTONDOWN || e.type == SDL_CONTROLLERBUTTONUP) ++edges;
        /*EVENT_ROUTING*/
        if (menu_owned) continue;
        /*MOTION_ROUTING*/
        /*HOTPLUG_ROUTING*/
    }
    return edges;
}
void edge(int port, SDL_GameControllerButton button, bool down) {
    assert(SDL_JoystickSetVirtualButton(SDL_GameControllerGetJoystick(g_pads[port]), button, down) == 0);
    SDL_JoystickUpdate(); // queue the edge, without dispatching it to the host
}
void neutral() {
    ps2::reset_native_input();
    g_desktop.focus = true;
    for (int port=0; port<2; ++port) {
        for (int b=0; b<SDL_CONTROLLER_BUTTON_MAX; ++b) edge(port,SDL_GameControllerButton(b),false);
    }
    drain();
    for (int port=0; port<2; ++port) {
        g_pad_buttons[port].reset();
        g_pad_triggers[port]=0;
        g_input_dispatcher.revoke(at1::input::Source::controller,unsigned(port));
        g_port_gate[port] = {};
        poll_port(port);
        assert(ps2::delivered[port] == 0);
    }
    ++ps2::frame;
}
void chord(int port, bool start_first=false) {
    const auto first = start_first ? SDL_CONTROLLER_BUTTON_START : SDL_CONTROLLER_BUTTON_BACK;
    const auto second = start_first ? SDL_CONTROLLER_BUTTON_BACK : SDL_CONTROLLER_BUTTON_START;
    edge(port,first,true); edge(port,second,true);
    edge(port,second,false); edge(port,first,false);
    assert(!SDL_GameControllerGetButton(g_pads[port],SDL_CONTROLLER_BUTTON_BACK));
    assert(!SDL_GameControllerGetButton(g_pads[port],SDL_CONTROLLER_BUTTON_START));
    assert(drain() == 4);
}
int device_index(SDL_JoystickID id) {
    for (int device=0; device<SDL_NumJoysticks(); ++device)
        if (SDL_JoystickGetDeviceInstanceID(device)==id) return device;
    return -1;
}

void verify_waiting_controller() {
    neutral();
    auto *second=g_pads[1];
    const auto old_id=SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(g_pads[0]));
    edge(0,SDL_CONTROLLER_BUTTON_A,true); drain(); poll_port(0);
    assert(ps2::delivered[0]==kCircle);

    // All ports are occupied at arrival. Holding confirm on the waiting pad
    // must not activate it early, or activate a menu after the other pad leaves.
    const int device=SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER,
        SDL_CONTROLLER_AXIS_MAX,SDL_CONTROLLER_BUTTON_MAX,0);
    assert(device>=0);
    auto *waiting=SDL_JoystickOpen(device);
    assert(waiting);
    const auto waiting_id=SDL_JoystickInstanceID(waiting);
    assert(SDL_JoystickSetVirtualButton(waiting,SDL_CONTROLLER_BUTTON_A,true)==0);
    SDL_JoystickUpdate();drain();
    assert(SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(g_pads[0]))==old_id);
    assert(g_pads[1]==second);

    assert(SDL_JoystickDetachVirtual(device_index(old_id))==0);
    drain(); ++ps2::frame; poll_port(0); poll_port(1);
    assert(g_pads[0] && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(g_pads[0]))==waiting_id);
    assert(g_pads[1]==second);
    assert(ps2::delivered[0]==0 && ps2::delivered[1]==0);
    assert(g_connection_gate[0].blocked());

    edge(0,SDL_CONTROLLER_BUTTON_A,false); drain(); ++ps2::frame; poll_port(0);
    assert(!g_connection_gate[0].blocked() && ps2::delivered[0]==0);
    edge(0,SDL_CONTROLLER_BUTTON_A,true); edge(0,SDL_CONTROLLER_BUTTON_A,false); drain();
    ++ps2::frame; poll_port(0);
    assert(ps2::delivered[0]==kCircle && ps2::delivered[1]==0);
    SDL_JoystickClose(waiting);
}

int main() {
    // The test owns three virtual pads. A real Windows controller enumerated
    // before them would take the first port freed by the hotplug scenario.
#ifdef _WIN32
    for (auto hint : {SDL_HINT_XINPUT_ENABLED, SDL_HINT_DIRECTINPUT_ENABLED,
                      SDL_HINT_JOYSTICK_HIDAPI, SDL_HINT_JOYSTICK_RAWINPUT, SDL_HINT_JOYSTICK_WGI})
        SDL_SetHintWithPriority(hint, "0", SDL_HINT_OVERRIDE);
#endif
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS,"1");
    assert(SDL_Init(SDL_INIT_GAMECONTROLLER) == 0);
    for (int port=0; port<2; ++port) {
        const int device = SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER,
            SDL_CONTROLLER_AXIS_MAX, SDL_CONTROLLER_BUTTON_MAX, 0);
        assert(device >= 0);
        open_pad(device);
        assert(g_pads[port]);
    }
    verify_waiting_controller();
    neutral();
    // Reset the guest while the same host input remains held. A logging
    // cache cannot be used to decide whether to publish a sample.
    keyboard_lx = 255;
    poll_port(0);
    assert(ps2::analog[0].axes[2] == 255);
    ps2::reset_native_input();
    assert(ps2::analog[0].connected && ps2::analog[0].axes[2] == 128);
    ++ps2::frame;
    poll_port(0);
    assert(ps2::analog[0].axes[2] == 255 && ps2::analog[0].axes[3] == 128);
    keyboard_lx = 128;
    neutral();
    auto &pointer=desktop_input::pointer_bridge();
    pointer.publish_environment({true,true,false,21,640,480,640,480});
    desktop_input::Surface rows{desktop_input::SurfaceKind::menu,8,ps2::frame};
    rows.can_hover=true;
    pointer.publish(rows);
    pointer.hover_window(ps2::frame,180,80,{0,0,640,480},21);
    edge(0,SDL_CONTROLLER_BUTTON_DPAD_DOWN,true);drain();
    desktop_input::PointerCommand command;
    assert(!pointer.take(ps2::frame,8,command)); // newer navigation owns focus
    edge(0,SDL_CONTROLLER_BUTTON_DPAD_DOWN,false);drain();
    pointer.hover_window(ps2::frame,180,90,{0,0,640,480},21);
    assert(pointer.take(ps2::frame,8,command) && command.action==desktop_input::PointerAction::hover);
    pointer.clear();
    neutral();
    // A complete four-edge chord can arrive during one hitch. Both actions
    // must reach the game on either port, in either order, without a timer.
    for(int port=0;port<2;++port)for(bool start_first:{false,true}) {
        neutral();
        chord(port,start_first);
        poll_port(port);
        assert(ps2::delivered[port] == (kStart | kSelect));
        ++ps2::frame;poll_port(port);assert(ps2::delivered[port] == 0);
    }
    neutral();
    edge(0,SDL_CONTROLLER_BUTTON_GUIDE,true);edge(0,SDL_CONTROLLER_BUTTON_GUIDE,false);drain();
    poll_port(0);assert(ps2::delivered[0]==0 && !g_port_gate[0].blocked());
    edge(0,SDL_CONTROLLER_BUTTON_A,true);edge(0,SDL_CONTROLLER_BUTTON_A,false);drain();
    ++ps2::frame;poll_port(0);assert(ps2::delivered[0]==kCircle);

    // A standalone Start keeps the one-frame pulse introduced by PR4.
    neutral(); edge(0,SDL_CONTROLLER_BUTTON_START,true); edge(0,SDL_CONTROLLER_BUTTON_START,false);
    assert(drain() == 2);
    poll_port(0); assert(ps2::delivered[0] == kStart);
    poll_port(0); assert(ps2::delivered[0] == kStart);
    ++ps2::frame; poll_port(0); assert(ps2::delivered[0] == 0);

    // Nonoverlapping taps in the same game tick also retain both presses.
    neutral(); edge(0,SDL_CONTROLLER_BUTTON_BACK,true); edge(0,SDL_CONTROLLER_BUTTON_BACK,false);
    edge(0,SDL_CONTROLLER_BUTTON_START,true); edge(0,SDL_CONTROLLER_BUTTON_START,false);
    assert(drain() == 4);
    poll_port(0); assert(ps2::delivered[0] == (kStart|kSelect));
    neutral(); edge(0,SDL_CONTROLLER_BUTTON_BACK,true); drain();
    poll_port(0); assert(ps2::delivered[0] == kSelect);
    edge(0,SDL_CONTROLLER_BUTTON_BACK,false); drain();
    ++ps2::frame;poll_port(0); assert(ps2::delivered[0] == 0);

    // Polling must not republish a pad after a newer keyboard action.
    neutral();edge(0,SDL_CONTROLLER_BUTTON_BACK,true);edge(0,SDL_CONTROLLER_BUTTON_BACK,false);drain();
    keymap::Config keys;keys.inputs[keymap::Circle]={4};
    g_input_dispatcher.desktop(keys,4,true);drain_native_actions();
    assert(ps2::at1_input_prompts::selected==ps2::at1_input_prompts::Device::keyboard_mouse);
    poll_port(0);
    assert(ps2::at1_input_prompts::selected==ps2::at1_input_prompts::Device::keyboard_mouse);
    g_input_dispatcher.desktop(keys,4,false);drain_native_actions();

    // A stick returned to center while the game was unfocused. The first
    // fresh push in that same direction must reclaim gamepad prompts.
    namespace hints=ps2::at1_input_prompts;
    const auto stick=[](Sint16 value) {
        auto *joy=SDL_GameControllerGetJoystick(g_pads[0]);
        assert(SDL_JoystickSetVirtualAxis(joy,SDL_CONTROLLER_AXIS_LEFTX,value)==0);
        SDL_JoystickUpdate();drain();++ps2::frame;poll_port(0);
    };
    stick(24000);
    assert(hints::selected!=hints::Device::keyboard_mouse);
    g_desktop.focus=false;stick(0);
    g_desktop.focus=true;stick(0);
    assert(!g_port_gate[0].blocked());
    g_input_dispatcher.desktop(keys,4,true);g_input_dispatcher.desktop(keys,4,false);drain_native_actions();
    assert(hints::selected==hints::Device::keyboard_mouse);
    stick(24000);
    assert(hints::selected!=hints::Device::keyboard_mouse);
    stick(0);

    // Neither button can activate gameplay behind another application.
    neutral(); g_desktop.focus = false; chord(0);
    poll_port(0); assert(ps2::delivered[0] == 0);

    // Removing Select while held revokes its event history. The replacement
    // controller's first Start must neither open PC settings nor inherit input.
    neutral(); edge(0,SDL_CONTROLLER_BUTTON_BACK,true); drain(); poll_port(0);
    const auto old_id=SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(g_pads[0]));
    assert(SDL_JoystickDetachVirtual(device_index(old_id)) == 0); drain();
    assert(!g_pads[0]); ++ps2::frame;poll_port(0); assert(ps2::delivered[0] == 0);
    const int replacement = SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER,
        SDL_CONTROLLER_AXIS_MAX, SDL_CONTROLLER_BUTTON_MAX, 0);
    assert(replacement >= 0);
    open_pad(replacement); assert(g_pads[0]); drain();poll_port(0);
    edge(0,SDL_CONTROLLER_BUTTON_START,true); edge(0,SDL_CONTROLLER_BUTTON_START,false); drain();
    ++ps2::frame;poll_port(0); assert(ps2::delivered[0] == kStart);

    // A newly connected device must first release every control. Its held
    // buttons/Select/trigger/stick cannot confirm, move or inherit a shortcut.
    // The keyboard on port 0 stays usable while either pad is waiting.
    const auto advance=[] {++ps2::frame;poll_port(0);poll_port(1);};
    for(int port=0;port<2;++port) {
        neutral();
        const auto old=SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(g_pads[port]));
        close_pad(old);
        const int device=SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER,
            SDL_CONTROLLER_AXIS_MAX,SDL_CONTROLLER_BUTTON_MAX,0);
        assert(device>=0);
        auto *physical=SDL_JoystickOpen(device);assert(physical);
        assert(SDL_JoystickSetVirtualButton(physical,SDL_CONTROLLER_BUTTON_A,true)==0);
        assert(SDL_JoystickSetVirtualButton(physical,SDL_CONTROLLER_BUTTON_BACK,true)==0);
        assert(SDL_JoystickSetVirtualAxis(physical,SDL_CONTROLLER_AXIS_RIGHTX,24000)==0);
        assert(SDL_JoystickSetVirtualAxis(physical,SDL_CONTROLLER_AXIS_LEFTY,24000)==0);
        assert(SDL_JoystickSetVirtualAxis(physical,SDL_CONTROLLER_AXIS_TRIGGERLEFT,32767)==0);
        SDL_JoystickUpdate();open_pad(device);assert(g_pads[port]);drain();
        keymap::Config desktop_keys;desktop_keys.inputs[keymap::Square]={4};
        keyboard_lx=255;g_input_dispatcher.desktop(desktop_keys,4,true);drain_native_actions();
        advance();
        assert(ps2::delivered[0]==kSquare && ps2::delivered[1]==0);
        assert(ps2::analog[port].axes[0]==128 && ps2::analog[0].axes[2]==255);
        assert(!g_port_gate[0].blocked());
        edge(port,SDL_CONTROLLER_BUTTON_GUIDE,true);edge(port,SDL_CONTROLLER_BUTTON_GUIDE,false);drain();
        SDL_Event capture{};capture.type=SDL_CONTROLLERBUTTONDOWN;capture.cbutton.button=SDL_CONTROLLER_BUTTON_A;
        capture.cbutton.which=SDL_JoystickInstanceID(physical);g_controls_capture=0;
        assert(system_controls_event(capture) && g_controls_capture==0);
        g_controls_capture=-1;
        assert(SDL_JoystickSetVirtualButton(physical,SDL_CONTROLLER_BUTTON_A,false)==0);
        assert(SDL_JoystickSetVirtualButton(physical,SDL_CONTROLLER_BUTTON_BACK,false)==0);
        SDL_JoystickUpdate();SDL_FlushEvents(SDL_CONTROLLERBUTTONDOWN,SDL_CONTROLLERBUTTONUP);
        drain();advance(); // missed release events cannot bypass the displaced stick/trigger
        assert(ps2::delivered[0]==kSquare && ps2::delivered[1]==0);
        assert(SDL_JoystickSetVirtualAxis(physical,SDL_CONTROLLER_AXIS_RIGHTX,0)==0);
        assert(SDL_JoystickSetVirtualAxis(physical,SDL_CONTROLLER_AXIS_LEFTY,0)==0);
        SDL_JoystickUpdate();drain();advance(); // the trigger alone still blocks
        assert(ps2::delivered[0]==kSquare && ps2::delivered[1]==0);
        assert(SDL_JoystickSetVirtualAxis(physical,SDL_CONTROLLER_AXIS_TRIGGERLEFT,-32768)==0);
        SDL_JoystickUpdate();drain();advance(); // neutral retires the connection gate
        assert(ps2::delivered[0]==kSquare && ps2::delivered[1]==0);
        g_controls_capture=0;assert(!system_controls_event(capture));g_controls_capture=-1;
        keyboard_lx=128;g_input_dispatcher.desktop(desktop_keys,4,false);drain_native_actions();
        edge(port,SDL_CONTROLLER_BUTTON_A,true);edge(port,SDL_CONTROLLER_BUTTON_A,false);drain();advance();
        assert(ps2::delivered[port]==kCircle && ps2::delivered[1-port]==0);
        SDL_JoystickClose(physical);
    }

    for (auto *pad : g_pads) SDL_GameControllerClose(pad);
    SDL_Quit();
    std::puts("SDL controller queue PASS: direct Select/Start, Guide, pulse, ownership and spare hotplug");
}
