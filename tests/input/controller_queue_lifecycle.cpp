// The runner inserts the production window event routing, menu admission and
// poll_port below. SDL's actual virtual device queues both edges before the
// host drains them, so its GetButton snapshot is already neutral at dispatch.
#include "at1_host_input.hpp"
#include "at1_settings_types.hpp"
#include "controller_button_state.hpp"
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
void reset_native_input(){input.reset_all();latched=0;}
bool native_input_replaying(){return false;}
void latch(){
 if(latched==frame)return;
 latched=frame;const auto value=input.latch();
 for(unsigned p=0;p<2;++p)delivered[p]=value.buttons(p);
}
std::uint64_t frames_run() { return frame; }
void set_pad_connected(int, bool) {}
void set_pad_pressure(int, std::uint8_t, int) {}
std::uint8_t axes[2][4]{{128,128,128,128},{128,128,128,128}};
void set_pad_axis(int axis, std::uint8_t value, int port) {axes[port][axis]=value;}
void set_pad_buttons(std::uint16_t buttons, int port) { delivered[port] = buttons; }
namespace at1_input_prompts { Device selected=Device::keyboard_mouse;void accepted_input(Device device){selected=device;} }
}
namespace quickmenu { enum class Command {}; }
at1_host_input::ControllerButtons g_pad_buttons[2];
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
int g_stick_step{};
std::string g_script, g_note_text;
bool scripted_pads() { return !g_script.empty(); }
struct {
    bool open = false;
    bool is_open() const { return open; }
} g_menu;
struct {
    bool focus = true;
    bool focused() const { return focus; }
    void suppress() {assert(false);} // no capture-owner loss in these connection cases
    bool owns(const SDL_Event &) const { return true; }
} g_desktop;
int open_attempts = 0;
bool refuse_open = false;
// Rendering/settings are the boundary: failure before opening models a
// pending display rollback. Input ownership must survive that refusal.
void open_menu(const char *, bool = false) {
    ++open_attempts;
    g_input_dispatcher.revoke(at1::input::Source::desktop,0);
    g_input_dispatcher.revoke(at1::input::Source::controller,0);
    ps2::reset_native_input();
    if (!refuse_open) g_menu.open = true;
}
bool is_menu_key(SDL_Scancode) { return false; }
// Compile the real native-capture admission guard. Binding edits and file
// writes remain a boundary after admission, outside this connection test.
/*BINDING_HELPERS*/
/*CONTROLS_ADMISSION*/
void window_pixels(int &w, int &h) { w=960; h=720; }
std::uint8_t keyboard_lx=128;
void read_keyboard(std::uint16_t &, std::uint8_t &lx, std::uint8_t &, std::uint8_t &, std::uint8_t &) {lx=keyboard_lx;}
void rumble(int) {}
const char *pad_kind(SDL_GameController *) { return "virtual"; }
const char *or_unknown(const char *name) { return name ? name : "a controller"; }
std::uint8_t axis(SDL_GameController *pad, SDL_GameControllerAxis a) {
    return std::uint8_t((int(SDL_GameControllerGetAxis(pad,a)) + 32768) >> 8);
}

void native_menu_action(const at1_host_input::RoutedAction &action) {
 if(action.event.edge==at1::input::Edge::press && action.event.action==at1::input::Action::menu)
  open_menu("queued action");
}
/*ACTION_DRAIN*/
/*CONTROLLER_CONNECTION*/
/*CONTROLLER_EVENT*/
/*MENU_ADMISSION*/
/*POLL_PORT*/
void poll_port(int port){poll_port_production(port);drain_native_actions();ps2::latch();}

int drain() {
    SDL_Event e;
    int edges = 0;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_CONTROLLERBUTTONDOWN || e.type == SDL_CONTROLLERBUTTONUP) ++edges;
        /*EVENT_ROUTING*/
        if (menu_owned) continue;
        /*HOTPLUG_ROUTING*/
    }
    return edges;
}
void edge(int port, SDL_GameControllerButton button, bool down) {
    assert(SDL_JoystickSetVirtualButton(SDL_GameControllerGetJoystick(g_pads[port]), button, down) == 0);
    SDL_JoystickUpdate(); // queue the edge, without dispatching it to the host
}
void neutral() {
    g_menu.open = false;
    ps2::reset_native_input();
    refuse_open = false;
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
    open_attempts = 0;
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
    // Regression: all four chord edges arrive during one hitch. Looking at
    // SDL's final snapshot misses the PC menu and leaks the retained Start.
    chord(0);
    assert(open_attempts == 1 && g_menu.is_open());
    poll_port(0); assert(ps2::delivered[0] == 0);
    g_menu.open = false;
    poll_port(0); poll_port(0);
    assert(ps2::delivered[0] == 0);

    neutral(); chord(0,true);
    assert(open_attempts == 1 && g_menu.is_open());
    poll_port(0); assert(ps2::delivered[0] == 0);

    // A refused settings entry still owns its chord; recovery must not turn
    // it into an in-game Start or delayed Select on this or the next frame.
    neutral(); refuse_open = true; chord(0);
    assert(open_attempts == 1 && !g_menu.is_open());
    poll_port(0); poll_port(0); ++ps2::frame; poll_port(0);
    assert(ps2::delivered[0] == 0);

    // A standalone Start keeps the one-frame pulse introduced by PR4.
    neutral(); edge(0,SDL_CONTROLLER_BUTTON_START,true); edge(0,SDL_CONTROLLER_BUTTON_START,false);
    assert(drain() == 2 && open_attempts == 0);
    poll_port(0); assert(ps2::delivered[0] == kStart);
    poll_port(0); assert(ps2::delivered[0] == kStart);
    ++ps2::frame; poll_port(0); assert(ps2::delivered[0] == 0);

    // Nonoverlapping taps are not a chord. Select's event bookkeeping never
    // bypasses the original deferred gameplay policy.
    neutral(); edge(0,SDL_CONTROLLER_BUTTON_BACK,true); edge(0,SDL_CONTROLLER_BUTTON_BACK,false);
    edge(0,SDL_CONTROLLER_BUTTON_START,true); edge(0,SDL_CONTROLLER_BUTTON_START,false);
    assert(drain() == 4 && open_attempts == 0);
    poll_port(0); assert(ps2::delivered[0] == (kStart|kSelect));
    neutral(); edge(0,SDL_CONTROLLER_BUTTON_BACK,true); drain();
    poll_port(0); assert(ps2::delivered[0] == 0);
    edge(0,SDL_CONTROLLER_BUTTON_BACK,false); drain();
    ++ps2::frame;poll_port(0); assert(ps2::delivered[0] == kSelect);

    // Last accepted event wins prompts. A deferred Select timer must not
    // republish the pad after a newer keyboard action in the same host pass.
    neutral();edge(0,SDL_CONTROLLER_BUTTON_BACK,true);edge(0,SDL_CONTROLLER_BUTTON_BACK,false);drain();
    keymap::Config keys;keys.inputs[keymap::Circle]={4};
    g_input_dispatcher.desktop(keys,4,true);drain_native_actions();
    assert(ps2::at1_input_prompts::selected==ps2::at1_input_prompts::Device::keyboard_mouse);
    poll_port(0);
    assert(ps2::at1_input_prompts::selected==ps2::at1_input_prompts::Device::keyboard_mouse);
    g_input_dispatcher.desktop(keys,4,false);drain_native_actions();

    // Only the first port owns the PC shortcut; inactive input cannot open it.
    neutral(); chord(1); assert(open_attempts == 0);
    neutral(); g_desktop.focus = false; chord(0);
    assert(open_attempts == 0); poll_port(0); assert(ps2::delivered[0] == 0);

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
    assert(open_attempts == 0); ++ps2::frame;poll_port(0); assert(ps2::delivered[0] == kStart);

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
        assert(ps2::axes[port][0]==128 && ps2::axes[0][2]==255);
        assert(!g_port_gate[0].blocked() && open_attempts==0);
        edge(port,SDL_CONTROLLER_BUTTON_GUIDE,true);edge(port,SDL_CONTROLLER_BUTTON_GUIDE,false);drain();
        assert(open_attempts==0); // connection ownership also gates the PC menu shortcut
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
        if (port == 0) assert(g_stick_step==0 && step_menu_stick(24000,g_stick_step)==1);
        sync_menu_stick(); // an initial held stick cannot swallow the first fresh menu step
        g_controls_capture=0;assert(!system_controls_event(capture));g_controls_capture=-1;
        keyboard_lx=128;g_input_dispatcher.desktop(desktop_keys,4,false);drain_native_actions();
        edge(port,SDL_CONTROLLER_BUTTON_A,true);edge(port,SDL_CONTROLLER_BUTTON_A,false);drain();advance();
        assert(ps2::delivered[port]==kCircle && ps2::delivered[1-port]==0);
        assert(open_attempts==0);SDL_JoystickClose(physical);
    }

    for (auto *pad : g_pads) SDL_GameControllerClose(pad);
    SDL_Quit();
    std::puts("SDL controller queue PASS: ordered chord, refused menu, pulse, Select, ownership and spare hotplug");
}
