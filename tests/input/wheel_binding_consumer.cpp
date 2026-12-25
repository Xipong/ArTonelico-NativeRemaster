// Exercise native System > PC Settings > Controls capture, then reload
// the changed map and send the same SDL wheel event through gameplay.
#include "at1_host_input.hpp"
#include "at1_settings_types.hpp"
#include <cassert>
#include <cstdio>
#include <iostream>
#include <string>
using at1::settings::StatusCode;
using ps2::at1_system_menu::Section;
keymap::Config g_keys;
desktop_input::State g_desktop;
at1_host_input::PortGate g_port_gate[2],g_connection_gate[2];
SDL_GameController *g_pads[2]{};
int g_controls_capture=keymap::Circle;
Section g_settings_section=Section::controls;
bool g_system_settings=true,g_controls_wait_release=false;
at1::settings::StatusMessage g_controls_note;
std::string saved;
unsigned writes=0;
namespace ps2::at1_system_menu { void host_publish(int){} }
int system_settings_view(){return 0;}
bool write_key_lines(const std::vector<int> &changed){
    ++writes;for(int action:changed)saved=keymap::with_inputs(saved,action,g_keys.inputs[action]);
    return true;
}
#include "capture_event.inc"
int main(){
    SDL_SetHint(SDL_HINT_VIDEODRIVER,"dummy");assert(SDL_Init(SDL_INIT_VIDEO)==0);
    auto *window=SDL_CreateWindow("NO GAME wheel binding",0,0,960,720,0);assert(window);
    g_desktop.bind(window);g_desktop.set_focus(true);
    unsigned cases=0;
    for(auto convention:{SDL_MOUSEWHEEL_NORMAL,SDL_MOUSEWHEEL_FLIPPED})for(int sign:{-1,1}){
        g_keys=keymap::defaults();g_controls_capture=keymap::Circle;saved=keymap::default_file_text();
        const auto before=writes;
        SDL_Event event{};event.type=SDL_MOUSEWHEEL;event.wheel.windowID=SDL_GetWindowID(window);
        event.wheel.x=0;event.wheel.y=sign;event.wheel.direction=convention;
        event.wheel.mouseX=480;event.wheel.mouseY=360;
        assert(system_controls_event(event));assert(g_controls_capture<0 && writes==before+1);
        const int expected=(sign>0)!=(convention==SDL_MOUSEWHEEL_FLIPPED)?keymap::kWheelUp:keymap::kWheelDown;
        assert(g_keys.inputs[keymap::Circle]==std::vector<int>{expected});
        auto reloaded=keymap::defaults();std::vector<std::string> problems;
        keymap::parse(saved,reloaded,problems);assert(problems.empty());
        assert(reloaded.inputs[keymap::Circle]==g_keys.inputs[keymap::Circle]);
        desktop_input::State state;state.bind(window);state.set_focus(true);
        state.handle(event,true,false,100);
        assert(desktop_input::project_source_pad(desktop_input::resolve_actions(reloaded,state.sample(100)))==(1u<<13));
        // The opposite physical scroll is not silently bound to confirm too.
        desktop_input::State opposite;opposite.bind(window);opposite.set_focus(true);
        event.wheel.y=-sign;opposite.handle(event,true,false,100);
        assert(!(desktop_input::project_source_pad(desktop_input::resolve_actions(reloaded,opposite.sample(100)))&(1u<<13)));
        ++cases;
    }
    const auto before=writes;g_controls_capture=keymap::Circle;
    SDL_Event zero{};zero.type=SDL_MOUSEWHEEL;zero.wheel.x=1;
    assert(system_controls_event(zero) && g_controls_capture==keymap::Circle && writes==before);
    SDL_DestroyWindow(window);SDL_Quit();
    std::cout<<"PASS actual capture -> assign -> saved keys -> reload -> SDL State -> Circle mask: "<<cases<<" wheel directions\n";
}
