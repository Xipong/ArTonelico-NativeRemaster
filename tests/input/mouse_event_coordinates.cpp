#include "desktop_input.hpp"
#include <cassert>
#include <climits>
#include <iostream>
int main() {
    SDL_SetHint(SDL_HINT_VIDEODRIVER,"dummy");
    assert(SDL_Init(SDL_INIT_VIDEO)==0);
    auto *window=SDL_CreateWindow("NO GAME event coordinates",0,0,960,720,0);
    assert(window);
    auto event=[&](int x,int y){SDL_Event e{};e.type=SDL_MOUSEBUTTONDOWN;
        e.button.windowID=SDL_GetWindowID(window);e.button.button=SDL_BUTTON_LEFT;
        e.button.x=x;e.button.y=y;return e;};
    int x=0,y=0;
    auto e=event(120,90);
    SDL_WarpMouseInWindow(window,700,600);
    assert(desktop_input::mouse_event_position(e,window,x,y) && x==120 && y==90);
    e.type=SDL_MOUSEMOTION;e.motion.windowID=SDL_GetWindowID(window);e.motion.x=210;e.motion.y=140;
    assert(desktop_input::mouse_event_position(e,window,x,y) && x==210 && y==140);
    e.motion.windowID+=1;assert(!desktop_input::mouse_event_position(e,window,x,y));
    assert(!desktop_input::mouse_event_position(e,nullptr,x,y));
    e={};e.type=SDL_KEYDOWN;assert(!desktop_input::mouse_event_position(e,window,x,y));

    auto *renderer=SDL_CreateRenderer(window,-1,SDL_RENDERER_SOFTWARE);
    assert(renderer && SDL_RenderSetLogicalSize(renderer,320,240)==0);
    e=event(160,120);assert(desktop_input::mouse_event_position(e,window,x,y)&&x==480&&y==360);
    // The actual State -> PointerBridge consumer must receive the converted
    // viewport center, not 160/960,120/720 or the latest polled cursor position.
    desktop_input::State state;state.bind(window);state.set_focus(true);
    state.publish_environment(false, true);
    auto &bridge=desktop_input::pointer_bridge();
    bridge.publish({desktop_input::SurfaceKind::menu,77,10,true,false});
    state.handle(e,true,false,10);desktop_input::PointerCommand command;
    assert(bridge.take(10,77,command));assert(command.x==32768&&command.y==32768);
    e.type=SDL_MOUSEBUTTONUP;state.handle(e,true,false,10);
    // Renderer letterboxing and game letterboxing are different transforms.
    SDL_SetWindowSize(window,1280,720);assert(SDL_RenderSetLogicalSize(renderer,320,240)==0);
    state.publish_environment(false, true);
    bridge.publish({desktop_input::SurfaceKind::menu,77,10,true,false});
    e=event(160,120);assert(desktop_input::mouse_event_position(e,window,x,y)&&x==640&&y==360);
    state.handle(e,true,false,10);assert(bridge.take(10,77,command));assert(command.x==32768&&command.y==32768);
    e.type=SDL_MOUSEBUTTONUP;state.handle(e,true,false,10);
    // Outside the logical viewport stays outside; no clamp turns a border
    // click into an edge-row activation.
    e=event(-20,120);state.handle(e,true,false,10);assert(!bridge.take(10,77,command));
    SDL_Event scroll{};scroll.type=SDL_MOUSEWHEEL;scroll.wheel.windowID=SDL_GetWindowID(window);
    scroll.wheel.mouseX=160;scroll.wheel.mouseY=120;scroll.wheel.y=1;
    assert(desktop_input::mouse_event_position(scroll,window,x,y)&&x==640&&y==360);
    state.handle(scroll,true,false,10);assert(state.sample(10).test(keymap::kWheelUp));
    assert(SDL_RenderSetLogicalSize(renderer,0,0)==0);
    e=event(640,360);assert(desktop_input::mouse_event_position(e,window,x,y)&&x==640&&y==360);
    SDL_MouseWheelEvent wheel{};
    for(int value:{INT_MIN,-2,-1,0,1,2,INT_MAX}){
        wheel.y=value;wheel.direction=SDL_MOUSEWHEEL_NORMAL;
        const auto magnitude=value==INT_MIN ? -INT_MAX : value;
        assert(desktop_input::wheel_vertical(wheel)==magnitude);
        wheel.direction=SDL_MOUSEWHEEL_FLIPPED;
        assert(desktop_input::wheel_vertical(wheel)==-magnitude);
    }
    SDL_DestroyRenderer(renderer);SDL_DestroyWindow(window);SDL_Quit();
    std::cout<<"PASS event-owned mouse coordinates, logical renderer, letterbox, real pointer bridge and wheel direction\n";
}
