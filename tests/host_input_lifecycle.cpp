// Real SDL event structs/window and production desktop/pad policies; no game data.
#include "at1_host_input.hpp"
#include <cassert>
#include <iostream>
#include <limits>

namespace ps2::at1_input_prompts {
// Only the thread-safe publication sink is replaced; activity/desktop handling
// under test are the exact host owners used by window.cpp.
static Device active=Device::keyboard_mouse;
void accepted_input(Device d) { active=d; }
}
int main() {
    using namespace at1_host_input;
    SelectGate select;
    assert(!select.poll(true,false,0));
    assert(!select.poll(true,false,299));
    assert(select.poll(true,false,300));
    assert(select.poll(false,false,301));
    assert(select.poll(false,false,380));
    assert(!select.poll(false,false,381));
    assert(!select.poll(true,false,400));
    assert(!select.poll(true,true,450));
    assert(!select.poll(false,false,451));
    // Detach during a hold or a short-tap window leaves no phantom Select.
    assert(!select.poll(true,false,500)); select.reset();
    assert(!select.poll(false,false,900));
    assert(!select.poll(true,false,901)); assert(select.poll(false,false,902));
    select.reset(); assert(!select.poll(false,false,903));
    // SDL's millisecond counter wraps after ~49 days; zero is a valid timestamp.
    assert(!select.poll(true,false,UINT32_MAX-100));
    assert(!select.poll(true,false,198));
    assert(select.poll(true,false,199));
    select.reset();
    assert(!select.poll(true,false,UINT32_MAX-5));
    assert(select.poll(false,false,UINT32_MAX-1));
    assert(select.poll(false,false,77)); assert(!select.poll(false,false,78));
    // A second press forming a menu combo must cancel the first pending tap.
    select.reset(); assert(!select.poll(true,false,10));
    assert(select.poll(false,false,11)); assert(!select.poll(true,true,12));
    assert(!select.poll(false,false,13));
    assert(neutral(0,128,128,128,128));
    assert(neutral(0,97,159,127,130));
    assert(!neutral(0,96,128,128,128));
    assert(!neutral(0,128,128,160,128));
    assert(!neutral(1,128,128,128,128));
    Activity activity;
    ps2::at1_input_prompts::accepted_input(prompts::Device::playstation);
    activity.disconnected();
    assert(prompts::active==prompts::Device::keyboard_mouse);
    auto config=defaults(); desktop_input::Snapshot accepted;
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
    SDL_Event e{}; e.type=SDL_CONTROLLERDEVICEADDED;
    activity.event(e,config,accepted,7,prompts::Device::xbox,true);
    assert(prompts::active==prompts::Device::keyboard_mouse);
    e={}; e.type=SDL_CONTROLLERBUTTONDOWN; e.cbutton.which=7;e.cbutton.button=SDL_CONTROLLER_BUTTON_A;
    activity.event(e,config,accepted,7,prompts::Device::xbox,false);
    assert(prompts::active==prompts::Device::keyboard_mouse);
    activity.event(e,config,accepted,7,prompts::Device::xbox,true);
    assert(prompts::active==prompts::Device::xbox);
    assert(pad_mask(SDL_CONTROLLER_BUTTON_A)==8192 && pad_mask(SDL_CONTROLLER_BUTTON_B)==16384);

    SDL_SetHint(SDL_HINT_VIDEODRIVER,"dummy");
    assert(SDL_Init(SDL_INIT_VIDEO)==0);
    auto *window=SDL_CreateWindow("NO GAME pointer lifecycle",0,0,960,720,0);
    assert(window);
    desktop_input::State state; state.bind(window); state.set_focus(true);
    state.publish_environment(false,false,true);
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
    state.publish_environment(false,false,true);
    bridge.publish({desktop_input::SurfaceKind::menu,generation,frame,true,false});
    e.type=SDL_MOUSEBUTTONDOWN;state.handle(e,true,false,frame);
    assert(bridge.take(frame,generation,command));
    assert(command.x==32768 && command.y==32768);
    assert(command.action==desktop_input::PointerAction::activate);
    assert(!desktop_input::buttons(config,state.sample(frame))); // never Square/Triangle
    // Held duplicate and release never re-activate the selected row.
    state.handle(e,true,false,frame);assert(!bridge.take(frame,generation,command));
    e.type=SDL_MOUSEBUTTONUP;state.handle(e,true,false,frame);
    // Letterbox areas don't activate the game at all.
    SDL_SetWindowSize(window,1280,720);
    e.type=SDL_MOUSEBUTTONDOWN;e.button.x=10;e.button.y=360;
    state.handle(e,true,false,frame);assert(!bridge.take(frame,generation,command));
    assert(!desktop_input::buttons(config,state.sample(frame)));
    // Focus loss revokes queued clicks, not just keyboard bits.
    e.type=SDL_MOUSEBUTTONUP;state.handle(e,true,false,frame);
    e.type=SDL_MOUSEBUTTONDOWN;e.button.x=640;state.handle(e,true,false,frame);
    state.set_focus(false);assert(!bridge.take(frame,generation,command));
    assert(state.sample(frame).none());
    SDL_DestroyWindow(window);SDL_Quit();
    std::cout << "host input lifecycle PASS: Select/reconnect, device prompts, blocked mouse, viewport, focus\n";
}
