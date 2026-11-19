// The actual window.cpp capture_event body is extracted unchanged by the runner.
// Only its host-menu/file sinks are controlled; key assignment, serialization,
// SDL event ingestion and PS2 mask production are the real production owners.
#include "desktop_input.hpp"
#include <cassert>
#include <cstdio>
#include <iostream>
#include <string>
struct Menu { bool capturing=true; int key_row() const{return keymap::Circle;} void stop_capture(){capturing=false;} } g_menu;
keymap::Config g_keys;
std::string g_key_note, saved;
unsigned paints=0,writes=0;
void menu_paint(){++paints;}
int mouse_input(Uint8 button){return desktop_input::mouse_input(button);}
bool write_key_lines(const std::vector<int> &changed){
    ++writes;for(int action:changed)saved=keymap::with_inputs(saved,action,g_keys.inputs[action]);
    return true;
}
#include "capture_event.inc"
int main(){
    SDL_SetHint(SDL_HINT_VIDEODRIVER,"dummy");assert(SDL_Init(SDL_INIT_VIDEO)==0);
    auto *window=SDL_CreateWindow("NO GAME wheel binding",0,0,960,720,0);assert(window);
    unsigned cases=0;
    for(auto convention:{SDL_MOUSEWHEEL_NORMAL,SDL_MOUSEWHEEL_FLIPPED})for(int sign:{-1,1}){
        g_keys=keymap::defaults();g_menu.capturing=true;saved=keymap::default_file_text();
        const auto before=writes;
        SDL_Event event{};event.type=SDL_MOUSEWHEEL;event.wheel.windowID=SDL_GetWindowID(window);
        event.wheel.x=0;event.wheel.y=sign;event.wheel.direction=convention;
        event.wheel.mouseX=480;event.wheel.mouseY=360;
        assert(capture_event(event));assert(!g_menu.capturing && writes==before+1);
        const int expected=(sign>0)!=(convention==SDL_MOUSEWHEEL_FLIPPED)?keymap::kWheelUp:keymap::kWheelDown;
        assert(g_keys.inputs[keymap::Circle]==std::vector<int>{expected});
        auto reloaded=keymap::defaults();std::vector<std::string> problems;
        keymap::parse(saved,reloaded,problems);assert(problems.empty());
        assert(reloaded.inputs[keymap::Circle]==g_keys.inputs[keymap::Circle]);
        desktop_input::State state;state.bind(window);state.set_focus(true);
        state.handle(event,true,false,100);
        assert(desktop_input::buttons(reloaded,state.sample(100))==(1u<<13));
        // The opposite physical scroll is not silently bound to confirm too.
        desktop_input::State opposite;opposite.bind(window);opposite.set_focus(true);
        event.wheel.y=-sign;opposite.handle(event,true,false,100);
        assert(!(desktop_input::buttons(reloaded,opposite.sample(100))&(1u<<13)));
        ++cases;
    }
    const auto before=writes;g_menu.capturing=true;
    SDL_Event zero{};zero.type=SDL_MOUSEWHEEL;zero.wheel.x=1;
    assert(capture_event(zero) && g_menu.capturing && writes==before);
    SDL_DestroyWindow(window);SDL_Quit();
    std::cout<<"PASS actual capture -> assign -> saved keys -> reload -> SDL State -> Circle mask: "<<cases<<" wheel directions\n";
}
