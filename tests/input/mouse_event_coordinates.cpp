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

    e=event(480,360);
    desktop_input::State state;state.bind(window);state.set_focus(true);
    state.publish_environment(false, true);
    auto &bridge=desktop_input::pointer_bridge();
    bridge.publish({desktop_input::SurfaceKind::menu,77,10,true,false});
    state.handle(e,true,false,10);desktop_input::PointerCommand command;
    assert(bridge.take(10,77,command));assert(command.x==32768&&command.y==32768);
    e.type=SDL_MOUSEBUTTONUP;state.handle(e,true,false,10);
    SDL_SetWindowSize(window,1280,720);
    state.publish_environment(false, true);
    bridge.publish({desktop_input::SurfaceKind::menu,77,10,true,false});
    e=event(640,360);assert(desktop_input::mouse_event_position(e,window,x,y)&&x==640&&y==360);
    state.handle(e,true,false,10);assert(bridge.take(10,77,command));assert(command.x==32768&&command.y==32768);
    e.type=SDL_MOUSEBUTTONUP;state.handle(e,true,false,10);
    // Outside the fitted game viewport stays outside; no clamp turns a border
    // click into an edge-row activation.
    e=event(20,360);state.handle(e,true,false,10);assert(!bridge.take(10,77,command));
    SDL_Event scroll{};scroll.type=SDL_MOUSEWHEEL;scroll.wheel.windowID=SDL_GetWindowID(window);
    scroll.wheel.mouseX=640;scroll.wheel.mouseY=360;scroll.wheel.y=1;
    assert(desktop_input::mouse_event_position(scroll,window,x,y)&&x==640&&y==360);
    state.handle(scroll,true,false,10);assert(state.sample(10).test(keymap::kWheelUp));
    e=event(640,360);assert(desktop_input::mouse_event_position(e,window,x,y)&&x==640&&y==360);
    desktop_input::Surface menu{desktop_input::SurfaceKind::menu,77,10,true,false};
    SDL_Event motion{};
    motion.type=SDL_MOUSEMOTION;
    motion.motion.windowID=SDL_GetWindowID(window);
    motion.motion.x=640;
    motion.motion.y=180;
    motion.motion.xrel=1;
    state.handle(motion,true,false,10);
    assert(!bridge.take(10,77,command)); // unchanged behavior on non-hover screens
    menu.can_hover=true;
    bridge.publish(menu);
    for(int i=0;i<64;++i) {
        motion.motion.x=577+i;
        state.handle(motion,true,false,10);
    }
    assert(bridge.take(10,77,command) && command.action==desktop_input::PointerAction::hover);
    assert(command.x==32768 && command.y==16384 && !bridge.take(10,77,command));
    // A click without another motion selects its own event position, even
    // with a different row's hover still waiting for the game to read it.
    state.handle(motion,true,false,10);
    e.type=SDL_MOUSEBUTTONUP;state.handle(e,true,false,10);
    e.type=SDL_MOUSEBUTTONDOWN;e.button.y=540;state.handle(e,true,false,10);
    assert(bridge.take(10,77,command) && command.action==desktop_input::PointerAction::activate);
    assert(command.y==49152 && !bridge.take(10,77,command));
    // Only the first physical down activates. Repeated downs and a release
    // above a different row must not confirm again or redirect the click.
    e.button.y=180;
    state.handle(e,true,false,10);
    e.type=SDL_MOUSEBUTTONUP;
    state.handle(e,true,false,10);
    state.handle(e,true,false,10);
    assert(!bridge.take(10,77,command));
    motion.motion.xrel=0;state.handle(motion,true,false,10);
    assert(!bridge.take(10,77,command)); // an idle mouse cannot take focus back
    motion.motion.xrel=1;state.handle(motion,true,false,10);
    motion.motion.x=20;state.handle(motion,true,false,10);
    assert(!bridge.take(10,77,command)); // latest motion landed in the side bar
    motion.motion.x=640;state.handle(motion,true,false,10);
    SDL_Event leave{};leave.type=SDL_WINDOWEVENT;leave.window.windowID=SDL_GetWindowID(window);
    leave.window.event=SDL_WINDOWEVENT_LEAVE;state.handle(leave,true,false,10);
    assert(!bridge.take(10,77,command));
    // A lost UP outside the client cannot swallow the next physical click.
    state.handle(event(600,180),true,false,10);
    assert(bridge.take(10,77,command));
    state.handle(motion,true,false,10); // no button held
    state.handle(event(600,330),true,false,10);
    assert(bridge.take(10,77,command) && command.action==desktop_input::PointerAction::activate);
    assert(command.y==330*65536/720);
    e.type=SDL_MOUSEBUTTONUP;state.handle(e,true,false,10);

    // High-resolution devices may send rounded y as well as preciseY.
    // Use one signal, preserve direction, and never cross a focus boundary.
    menu.can_adjust=true;
    bridge.publish(menu);
    scroll.wheel.preciseY=0.25f;
    scroll.wheel.direction=SDL_MOUSEWHEEL_FLIPPED;
    for(int i=0;i<3;++i) state.handle(scroll,true,false,10);
    assert(!bridge.take(10,77,command));
    state.set_focus(false);state.set_focus(true);
    bridge.publish(menu);
    scroll.wheel.y=0;
    for(int i=0;i<3;++i) state.handle(scroll,true,false,10);
    assert(!bridge.take(10,77,command));
    state.handle(scroll,true,false,10);
    assert(bridge.take(10,77,command) && command.action==desktop_input::PointerAction::decrement);
    assert(!bridge.take(10,77,command));

    SDL_MouseWheelEvent wheel{};
    for(int value:{INT_MIN,-2,-1,0,1,2,INT_MAX}){
        wheel.y=value;wheel.direction=SDL_MOUSEWHEEL_NORMAL;
        assert(desktop_input::wheel_vertical(wheel)==value);
        wheel.direction=SDL_MOUSEWHEEL_FLIPPED;
        assert(desktop_input::wheel_vertical(wheel)==(value==INT_MIN?INT_MAX:-value));
    }
    SDL_DestroyWindow(window);SDL_Quit();
    std::cout<<"PASS event-owned mouse coordinates, letterbox, real pointer bridge and wheel direction\n";
}
