// Real SDL event structs/window and production desktop/pad policies; no game data.
#include "at1_host_input.hpp"
#include "input_dispatcher.hpp"
#include <cassert>
#include <iostream>
#include <limits>

namespace ps2 {
std::uint64_t frames_run(){return 20;}
static bool replaying=false;
bool native_input_replaying(){return replaying;}
}
namespace ps2::at1_input_prompts {
// Only the thread-safe publication sink is replaced; activity/desktop handling
// under test are the exact host owners used by window.cpp.
static Device active=Device::keyboard_mouse;
void accepted_input(Device d) { active=d; }
}
int main() {
    using namespace at1_host_input;
    PortGate gate;
    gate.suspend();
    assert(!gate.deliver(true,neutral(1,128,128,128,128)) && gate.blocked()); // Select held
    assert(!gate.deliver(true,true) && !gate.blocked()); // neutral clears the barrier
    assert(gate.deliver(true,false));
    assert(!gate.deliver(false,true) && gate.blocked());
    assert(neutral(0,128,128,128,128));
    assert(neutral(0,97,159,127,130));
    assert(!neutral(0,96,128,128,128));
    assert(!neutral(0,128,128,160,128));
    assert(!neutral(1,128,128,128,128));
    Activity activity;
    ps2::at1_input_prompts::accepted_input(prompts::Device::playstation);
    activity.disconnected();
    assert(prompts::active==prompts::Device::keyboard_mouse);
    auto config=keymap::defaults();
    // Unknown options are diagnosed while independent bindings still parse.
    const std::string legacy="Mouse Stick = right\nmouse_speed=4\nmouse_invert=xy\nmouse_deadzone=20\n"
        "cross=Mouse X1\nsquare=Wheel Down\nmouse_stick_typo=left\n";
    auto legacy_config=keymap::defaults();std::vector<std::string> problems;
    keymap::parse(legacy,legacy_config,problems);
    assert(problems.size()==5 && problems.back().find("mouse_stick_typo")!=std::string::npos);
    assert(legacy_config.inputs[keymap::Cross]==std::vector<int>{keymap::kMouseX1});
    assert(legacy_config.inputs[keymap::Square]==std::vector<int>{keymap::kWheelDown});
    assert(keymap::with_inputs(legacy,keymap::Cross,{keymap::kMouseX2}).starts_with(
        "Mouse Stick = right\nmouse_speed=4\nmouse_invert=xy\nmouse_deadzone=20\n"));
    for(const auto* name:{"mouse_stick","mouse_speed","mouse_invert","mouse_deadzone"})
        assert(keymap::default_file_text().find(name)==std::string::npos);

    const std::string old_names = "jump=J\r\nx=A\r\npause=P\r\nkeycard=K\r\n# preserve\r\n";
    const std::string alias_file = "cross=F\r\n" + old_names;
    const auto alias_edit = keymap::with_inputs(alias_file, keymap::Cross, {keymap::kWheelDown});
    auto alias_config = keymap::defaults();
    std::vector<std::string> alias_problems;
    keymap::parse(alias_edit, alias_config, alias_problems);
    assert(alias_problems.size()==4 && alias_config.inputs[keymap::Cross] == std::vector<int>{keymap::kWheelDown});
    assert(alias_edit.ends_with(old_names));

    const std::string annotated="circle=K\r\ncircle = Enter  # talk\r\nlook = crisp # filter";
    const auto edited=keymap::with_look(keymap::with_inputs(annotated,keymap::Circle,{SDL_SCANCODE_U}),2);
    assert(edited.starts_with("circle=K\r\n") && edited.find("  # talk\r\n")!=std::string::npos);
    assert(edited.ends_with(" # filter"));
    auto readback=keymap::defaults();problems.clear();
    keymap::parse(edited,readback,problems);
    assert(problems.empty() && readback.inputs[keymap::Circle]==std::vector<int>{SDL_SCANCODE_U} && readback.look==2);

    assert(key_label(config,keymap::Circle).mark==prompts::Mark::enter);
    assert(key_label(config,keymap::Circle).text=="ENTER");
    assert(key_label(config,keymap::Cross).mark==prompts::Mark::keycap);
    const std::pair<int,prompts::Mark> bindings[]={
        {SDL_SCANCODE_SPACE,prompts::Mark::space},
        {SDL_SCANCODE_BACKSPACE,prompts::Mark::backspace},
        {SDL_SCANCODE_TAB,prompts::Mark::tab},
        {SDL_SCANCODE_LSHIFT,prompts::Mark::shift},
        {SDL_SCANCODE_RSHIFT,prompts::Mark::shift},
        {keymap::kMouseLeft,prompts::Mark::mouse_left},
        {keymap::kMouseRight,prompts::Mark::mouse_right},
        {keymap::kMouseMiddle,prompts::Mark::mouse_middle},
        {keymap::kMouseX1,prompts::Mark::mouse_x1},
        {keymap::kMouseX2,prompts::Mark::mouse_x2},
        {keymap::kWheelUp,prompts::Mark::wheel_up},
        {keymap::kWheelDown,prompts::Mark::wheel_down}};
    for(auto [input,mark]:bindings){auto custom=config;custom.inputs[keymap::Circle]={input};
        assert(key_label(custom,keymap::Circle).mark==mark);}
    auto keypad=config;keypad.inputs[keymap::Circle]={SDL_SCANCODE_KP_ENTER};
    assert(key_label(keypad,keymap::Circle).text=="KPENT"&&key_label(keypad,keymap::Circle).mark==prompts::Mark::keycap);
    auto unbound=config;unbound.inputs[keymap::Circle].clear();
    assert(key_label(unbound,keymap::Circle).mark==prompts::Mark::none);
    auto rebound=config;problems.clear();
    keymap::parse("circle=PgDn,Space\ncross=Caps,Backspace\nstart=F4\n",rebound,problems);
    assert(problems.empty());
    assert((key_label(rebound,keymap::Circle)==prompts::Label{prompts::Mark::keycap,"PGDN"}));
    assert((key_label(rebound,keymap::Cross)==prompts::Label{prompts::Mark::keycap,"CAPS"}));
    assert((key_label(rebound,keymap::Start)==prompts::Label{prompts::Mark::keycap,"F4"}));
    const auto pressed=[](int key){desktop_input::Snapshot snapshot;return snapshot.set(key);};
    assert(desktop_input::project_source_pad(desktop_input::resolve_actions(config,pressed(SDL_SCANCODE_RETURN)))==0x2000);
    assert(desktop_input::project_source_pad(desktop_input::resolve_actions(config,pressed(SDL_SCANCODE_SPACE)))==0x2000);
    assert(desktop_input::project_source_pad(desktop_input::resolve_actions(config,pressed(SDL_SCANCODE_P)))==0x0008);
    assert(desktop_input::project_source_pad(desktop_input::resolve_actions(rebound,pressed(SDL_SCANCODE_PAGEDOWN)))==0x2000);
    assert(desktop_input::project_source_pad(desktop_input::resolve_actions(rebound,pressed(SDL_SCANCODE_SPACE)))==0x2000);
    assert(desktop_input::project_source_pad(desktop_input::resolve_actions(rebound,pressed(SDL_SCANCODE_F4)))==0x0008);
    assert(desktop_input::project_source_pad(desktop_input::resolve_actions(rebound,pressed(SDL_SCANCODE_RETURN)))==0);
    assert(desktop_input::project_source_pad(desktop_input::resolve_actions(rebound,pressed(SDL_SCANCODE_P)))==0);
    SDL_Event e{}; e.type=SDL_CONTROLLERDEVICEADDED;
    activity.motion(e,7,prompts::Device::xbox,true);
    assert(prompts::active==prompts::Device::keyboard_mouse);
    e={}; e.type=SDL_CONTROLLERAXISMOTION; e.caxis.which=7;e.caxis.axis=SDL_CONTROLLER_AXIS_LEFTX;e.caxis.value=20000;
    activity.motion(e,7,prompts::Device::xbox,false);
    assert(prompts::active==prompts::Device::keyboard_mouse);
    activity.motion(e,7,prompts::Device::xbox,true);
    assert(prompts::active==prompts::Device::xbox);
    const auto deflection = [&](int value, Uint8 axis = SDL_CONTROLLER_AXIS_LEFTX,
                                SDL_JoystickID pad = 7, bool allowed = true) {
        prompts::accepted_input(prompts::Device::keyboard_mouse);
        e.caxis.which = pad;
        e.caxis.axis = axis;
        e.caxis.value = Sint16(value);
        activity.motion(e, 7, prompts::Device::xbox, allowed);
        return prompts::active == prompts::Device::xbox;
    };
    assert(!deflection(24000)); // held after the first activation
    assert(!deflection(8000) && !deflection(24000));
    assert(!deflection(7999) && !deflection(16000) && deflection(16001));
    assert(!deflection(-16000) && deflection(-16001));
    assert(!deflection(0, SDL_CONTROLLER_AXIS_LEFTX, 9));
    assert(!deflection(0, SDL_CONTROLLER_AXIS_LEFTX, 7, false));
    assert(!deflection(-20000)); // foreign and blocked events cannot rearm
    assert(!deflection(-32768, SDL_CONTROLLER_AXIS_TRIGGERLEFT));
    assert(deflection(20000, SDL_CONTROLLER_AXIS_TRIGGERLEFT));
    assert(!deflection(24000, SDL_CONTROLLER_AXIS_MAX));
    activity.rearm_motion();
    assert(deflection(-20000));
    e={};e.type=SDL_MOUSEMOTION;e.motion.xrel=300;e.motion.yrel=300;
    activity.motion(e,7,prompts::Device::xbox,true);
    assert(prompts::active==prompts::Device::xbox); // movement alone is pointer intent, not a game action

    assert(pad_mask(SDL_CONTROLLER_BUTTON_A)==8192 && pad_mask(SDL_CONTROLLER_BUTTON_B)==16384);

    // All D-pad and left-stick combinations must agree before and after the
    // lease transition, including diagonal and opposing bindings.
    keymap::Config directions;
    for(int i=0;i<8;++i)directions.inputs[i]={i+1};
    for(unsigned mask=0;mask<256;++mask) {
        InputDispatcher navigation;
        for(int i=0;i<8;++i)if(mask&(1u<<i))navigation.desktop(directions,i+1,true);
        navigation.set_menu_navigation(directions,true);
        const auto keys=desktop_input::resolve_actions(directions,desktop_input::Snapshot(mask<<1));
        const int x=int(bool(mask&0x88))-int(bool(mask&0x44));
        const int y=int(bool(mask&0x22))-int(bool(mask&0x11));
        const auto expected=(x>0?32:x<0?128:0)|(y>0?64:y<0?16:0);
        assert(menu_keyboard_buttons(keys)==expected);
        assert(at1::input::source_buttons(navigation.held(Source::navigation,0))==expected);
        navigation.set_menu_navigation(directions,false);
        assert(!navigation.held(Source::navigation,0) && navigation.held(Source::desktop,0)==mask);
    }

    SDL_SetHint(SDL_HINT_VIDEODRIVER,"dummy");
    assert(SDL_Init(SDL_INIT_VIDEO)==0);
    auto *window=SDL_CreateWindow("NO GAME pointer lifecycle",0,0,960,720,0);
    assert(window);
    desktop_input::State state; state.bind(window); state.set_focus(true);
    state.publish_environment(false, true);
    auto &bridge=desktop_input::pointer_bridge();
    constexpr std::uint64_t frame=10, generation=77;
    bridge.publish({desktop_input::SurfaceKind::menu,generation,frame,true,false});
    e={};e.type=SDL_MOUSEBUTTONDOWN;e.button.windowID=SDL_GetWindowID(window);
    e.button.button=SDL_BUTTON_LEFT;e.button.x=480;e.button.y=360;
    state.handle(e,false,false,frame); // same guard as blocked host input
    desktop_input::PointerCommand command;
    assert(!bridge.take(frame,generation,command));
    assert(!bridge.environment().focused);
    e.type=SDL_MOUSEBUTTONUP;state.handle(e,false,false,frame);
    state.publish_environment(false, true);
    bridge.publish({desktop_input::SurfaceKind::menu,generation,frame,true,false});
    e.type=SDL_MOUSEBUTTONDOWN;state.handle(e,true,false,frame);
    assert(bridge.take(frame,generation,command));
    assert(command.x==32768 && command.y==32768);
    assert(command.action==desktop_input::PointerAction::activate);
    assert(!desktop_input::project_source_pad(desktop_input::resolve_actions(config,state.sample(frame)))); // never Square/Triangle
    // Held duplicate and release never re-activate the selected row.
    state.handle(e,true,false,frame);assert(!bridge.take(frame,generation,command));
    e.type=SDL_MOUSEBUTTONUP;state.handle(e,true,false,frame);
    // Letterbox areas don't activate the game at all.
    SDL_SetWindowSize(window,1280,720);
    e.type=SDL_MOUSEBUTTONDOWN;e.button.x=10;e.button.y=360;
    state.handle(e,true,false,frame);assert(!bridge.take(frame,generation,command));
    assert(!desktop_input::project_source_pad(desktop_input::resolve_actions(config,state.sample(frame))));
    // Focus loss revokes queued clicks, not just keyboard bits.
    e.type=SDL_MOUSEBUTTONUP;state.handle(e,true,false,frame);
    e.type=SDL_MOUSEBUTTONDOWN;e.button.x=640;state.handle(e,true,false,frame);
    state.set_focus(false);assert(!bridge.take(frame,generation,command));
    assert(state.sample(frame).none());
    // Actual SDL desktop producer -> shared action queue -> game timeline.
    InputDispatcher actions;at1::input::Timeline<> game;
    keymap::Config stream_keys;stream_keys.inputs[keymap::Circle]={SDL_SCANCODE_A};
    stream_keys.inputs[keymap::Cross]={keymap::kMouseX1};
    desktop_input::State streamed;streamed.bind(window);streamed.set_focus(true);
    at1_host_input::connect_desktop(streamed, stream_keys, actions);
    SDL_Event edge{};edge.type=SDL_KEYDOWN;edge.key.windowID=SDL_GetWindowID(window);edge.key.keysym.scancode=SDL_SCANCODE_A;
    streamed.handle(edge,true,false,20);edge.type=SDL_KEYUP;streamed.handle(edge,true,false,20);
    edge={};edge.type=SDL_MOUSEBUTTONDOWN;edge.button.windowID=SDL_GetWindowID(window);
    edge.button.button=SDL_BUTTON_X1;edge.button.x=640;edge.button.y=360;
    streamed.handle(edge,true,false,20);edge.type=SDL_MOUSEBUTTONUP;streamed.handle(edge,true,false,20);
    actions.drain([&](const RoutedAction &action){game.submit(action.event);});
    auto input_frame=game.latch();assert(input_frame.count==4);
    assert(input_frame.buttons(0)==((1u<<13)|(1u<<14)) && !input_frame.down[0]);
    assert(!game.latch().buttons(0));
    // A release outside the window may arrive only as the next motion's
    // button mask. A missed UP must not swallow a fresh confirm/back click.
    stream_keys.inputs[keymap::Circle]={keymap::kMouseMiddle,keymap::kMouseX1,keymap::kMouseX2};
    stream_keys.inputs[keymap::Cross].clear();
    for (auto button:{SDL_BUTTON_MIDDLE,SDL_BUTTON_X1,SDL_BUTTON_X2}) {
        const auto dispatch=[&](const SDL_Event &event){
            streamed.handle(event,true,false,20);
            actions.drain([&](const RoutedAction &action){game.submit(action.event);});
            return game.latch();
        };
        edge.type=SDL_MOUSEBUTTONDOWN;edge.button.button=button;
        assert(dispatch(edge).buttons(0)==(1u<<13));
        SDL_Event move{};move.type=SDL_MOUSEMOTION;move.motion.windowID=SDL_GetWindowID(window);
        move.motion.state=SDL_BUTTON(button);
        assert(dispatch(move).buttons(0)==(1u<<13));
        move.motion.state=0;
        assert(!dispatch(move).buttons(0));
        assert(dispatch(edge).buttons(0)==(1u<<13));
        edge.type=SDL_MOUSEBUTTONUP;assert(!dispatch(edge).buttons(0));
    }
    // A single multi-detent SDL event traverses the actual host sink and
    // produces separate legacy button presses, in the correct direction.
    stream_keys.inputs[keymap::Circle]={SDL_SCANCODE_A,keymap::kWheelUp};
    edge={};edge.type=SDL_MOUSEWHEEL;edge.wheel.windowID=SDL_GetWindowID(window);
    edge.wheel.mouseX=640;edge.wheel.mouseY=360;
    edge.wheel.y=-3;edge.wheel.direction=SDL_MOUSEWHEEL_FLIPPED;
    streamed.handle(edge,true,false,20);
    actions.drain([&](const RoutedAction &action){game.submit(action.event);});
    input_frame=game.latch();
    assert(input_frame.count==6 && input_frame.buttons(0)==(1u<<13));
    for(int n=1;n<3;++n){assert(!game.latch().buttons(0));assert(game.latch().buttons(0)==(1u<<13));}
    assert(!game.latch().buttons(0));
    // One wheel event bound to many actions can exhaust the dispatcher.
    // The entire physical event is retired, including the remaining detents.
    const auto normal_keys=stream_keys;
    for(int a=0;a<keymap::kChangeableCount;++a)stream_keys.inputs[a]={keymap::kWheelUp};
    stream_keys.inputs[keymap::LeftUp]={SDL_SCANCODE_W};
    SDL_Event held{};
    held.type=SDL_KEYDOWN;held.key.windowID=SDL_GetWindowID(window);held.key.keysym.scancode=SDL_SCANCODE_W;
    streamed.handle(held,true,false,20);
    assert(streamed.sample(20).test(SDL_SCANCODE_W));
    edge.wheel.y=-16;
    streamed.handle(edge,true,false,20);
    bool reset_seen=false;
    actions.drain([&](const RoutedAction &action){
        assert(action.event.edge==Edge::reset);
        reset_seen=true;
        game.revoke(action.event.source,action.event.port);
    });
    assert(reset_seen && !game.latch().buttons(0));
    const auto neutralized=streamed.sample(20);
    assert(!neutralized.test(keymap::kWheelUp) && !neutralized.test(SDL_SCANCODE_W));
    streamed.handle(held,true,false,20);
    assert(!streamed.sample(20).test(SDL_SCANCODE_W));
    held.type=SDL_KEYUP;streamed.handle(held,true,false,20);
    // The next physical event must be accepted without any leftover actions.
    stream_keys=normal_keys;
    edge.wheel.y=-1;
    streamed.handle(edge,true,false,20);
    actions.drain([&](const RoutedAction &action){game.submit(action.event);});
    input_frame=game.latch();
    assert(input_frame.count==2 && input_frame.buttons(0)==(1u<<13));
    assert(!game.latch().buttons(0));
    // Grant the lease immediately before the first event, without an earlier
    // read_keyboard/poll_port call. A whole W tap must still become menu Up.
    stream_keys.inputs[keymap::LeftUp]={SDL_SCANCODE_W};
    streamed.publish_environment(false,true);
    desktop_input::keyboard_navigation().publish(20,bridge.environment().viewport_revision);
    edge={};edge.type=SDL_KEYDOWN;edge.key.windowID=SDL_GetWindowID(window);edge.key.keysym.scancode=SDL_SCANCODE_W;
    streamed.handle(edge,true,false,20);edge.type=SDL_KEYUP;streamed.handle(edge,true,false,20);
    actions.drain([&](const RoutedAction &action){
        if(action.event.edge==Edge::reset)game.revoke(action.event.source,action.event.port);else game.submit(action.event);
    });
    assert(game.latch().buttons(0)==(1u<<4));assert(!game.latch().buttons(0));
    desktop_input::keyboard_navigation().revoke();
    // Native row clicks use that same queue; the final owner rechecks the lease.
    bridge.publish_environment({true,true,false,7});
    bridge.publish({desktop_input::SurfaceKind::menu,99,20,true,true});
    bridge.set_event_sink([&](const desktop_input::PointerDispatch &command){actions.pointer(command);});
    bridge.click(20,32768,32768,false);assert(!bridge.take(20,99,command));
    actions.drain([&](const RoutedAction &action){assert(action.target==Target::pointer);assert(bridge.submit(action.pointer,20));});
    assert(bridge.take(20,99,command)&&command.action==desktop_input::PointerAction::activate);
    bridge.click(20,32768,32768,false);bridge.clear();
    actions.drain([&](const RoutedAction &action){assert(!bridge.submit(action.pointer,20));});
    // Exercise the real SDL sink with Escape in all three contexts. A held
    // press in the field cannot back out of a menu that opens afterwards.
    streamed.publish_environment(false,true);
    edge={};edge.type=SDL_KEYDOWN;edge.key.windowID=SDL_GetWindowID(window);edge.key.keysym.scancode=SDL_SCANCODE_ESCAPE;
    auto deliver_escape=[&](const RoutedAction &action){
        if(action.target==Target::pointer)assert(bridge.submit(action.pointer,20));
        else if(action.event.edge==Edge::reset)game.revoke(action.event.source,action.event.port);
        else game.submit(action.event);
    };
    streamed.handle(edge,true,false,20);actions.drain(deliver_escape);assert(!game.latch().buttons(0));
    desktop_input::keyboard_navigation().publish(20,bridge.environment().viewport_revision);
    streamed.handle(edge,true,false,20);actions.drain(deliver_escape);assert(!game.latch().buttons(0));
    edge.type=SDL_KEYUP;streamed.handle(edge,true,false,20);
    edge.type=SDL_KEYDOWN;streamed.handle(edge,true,false,20);actions.drain(deliver_escape);
    assert(game.latch().buttons(0)==(1u<<14) && !game.latch().buttons(0));
    edge.type=SDL_KEYUP;streamed.handle(edge,true,false,20);
    desktop_input::Surface panel{desktop_input::SurfaceKind::menu,100,20,false,true};
    bridge.publish(panel);
    auto &keyboard=desktop_input::keyboard_navigation();
    const desktop_input::SettingsKeyboardScope settings{0x100000,15};
    keyboard.publish(20,bridge.environment().viewport_revision,settings);
    bridge.click(20,32768,32768,false);actions.drain(deliver_escape);
    assert(bridge.take(20,100,command)&&command.action==desktop_input::PointerAction::activate);
    bridge.clear(); // System consumed the mouse adjustment. There is no newer picture yet.
    edge.type=SDL_KEYDOWN;streamed.handle(edge,true,false,20);actions.drain(deliver_escape);
    assert(!game.latch().buttons(0) && "The pending PC edit turned a physical Escape into guest Cancel");
    keyboard.revoke(); // the pending transaction also retires the rendered arrow lease
    assert(!keyboard.take_settings_finish({settings.header,settings.epoch+1}));
    assert(keyboard.take_settings_finish(settings));
    streamed.handle(edge,true,false,20);actions.drain(deliver_escape);
    assert(!keyboard.take_settings_finish(settings)); // duplicate DOWN is not another physical press
    edge.key.repeat=1;streamed.handle(edge,true,false,20);edge.key.repeat=0;
    assert(!keyboard.take_settings_finish(settings));
    edge.type=SDL_KEYUP;streamed.handle(edge,true,false,20);
    ps2::replaying=true;
    edge.type=SDL_KEYDOWN;streamed.handle(edge,true,false,20);actions.drain(deliver_escape);
    assert(!keyboard.take_settings_finish(settings) && !game.latch().buttons(0));
    edge.type=SDL_KEYUP;streamed.handle(edge,true,false,20);
    ps2::replaying=false;
    edge.type=SDL_KEYDOWN;streamed.handle(edge,true,false,20);actions.drain(deliver_escape);
    streamed.set_focus(false);streamed.set_focus(true);actions.drain(deliver_escape);
    assert(!keyboard.take_settings_finish(settings)); // no pre-focus-loss input after regain
    bridge.set_event_sink({});
    SDL_DestroyWindow(window);SDL_Quit();
    std::cout << "host input lifecycle PASS: Select/reconnect, device prompts, blocked mouse, viewport, focus\n";
}
