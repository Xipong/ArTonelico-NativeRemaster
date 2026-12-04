#include "sdl_input_events.hpp"
#include <array>
#include <cassert>
#include <climits>
#include <iostream>
namespace legacy {
#include "sdl_input_events_legacy.inc"
}
int main() {
    SDL_SetMainReady();
    assert(SDL_Init(SDL_INIT_VIDEO)==0);
    auto *w=SDL_CreateWindow("decoder",0,0,800,600,SDL_WINDOW_HIDDEN);
    auto *other=SDL_CreateWindow("other",0,0,320,240,SDL_WINDOW_HIDDEN);
    assert(w&&other);
    for(int b=0;b<256;++b)assert(desktop_input::mouse_input(Uint8(b))==legacy::mouse_input(Uint8(b)));
    for(int y:{INT_MIN,-100,-1,0,1,100,INT_MAX})for(Uint32 d:{Uint32(SDL_MOUSEWHEEL_NORMAL),Uint32(SDL_MOUSEWHEEL_FLIPPED),Uint32(99)}){
        SDL_MouseWheelEvent wheel{};wheel.y=y;wheel.direction=d;
        const auto magnitude=y==INT_MIN ? -INT_MAX : y;
        assert(desktop_input::wheel_vertical(wheel)==(d==SDL_MOUSEWHEEL_FLIPPED ? -magnitude : magnitude));
    }
    unsigned cases=0;
    auto check=[&] {
        for(Uint32 type:{Uint32(SDL_KEYDOWN),Uint32(SDL_KEYUP),Uint32(SDL_MOUSEBUTTONDOWN),Uint32(SDL_MOUSEBUTTONUP),Uint32(SDL_MOUSEMOTION),Uint32(SDL_MOUSEWHEEL),Uint32(SDL_WINDOWEVENT),Uint32(SDL_QUIT),Uint32(SDL_USEREVENT)})
        for(Uint32 id:{Uint32(0),SDL_GetWindowID(w),SDL_GetWindowID(other)})
        for(int xy:{-10000,-1,0,1,200,800,10000}) {
            SDL_Event e{};e.type=type;
            // All admitted SDL event records have the same windowID offset.
            e.window.windowID=id;
            if(type==SDL_MOUSEMOTION){e.motion.x=xy;e.motion.y=xy+3;}
            if(type==SDL_MOUSEBUTTONDOWN||type==SDL_MOUSEBUTTONUP){e.button.x=xy;e.button.y=xy+3;}
#if SDL_VERSION_ATLEAST(2,26,0)
            if(type==SDL_MOUSEWHEEL){e.wheel.mouseX=xy;e.wheel.mouseY=xy+3;}
#endif
            assert(desktop_input::event_window(e)==legacy::event_window(e));
            assert(desktop_input::desktop_event(e)==legacy::desktop_event(e));
            for(SDL_Window *window:{static_cast<SDL_Window*>(nullptr),w,other}){
                int ax=123,ay=456,bx=ax,by=ay;
                assert(desktop_input::mouse_event_position(e,window,ax,ay)==legacy::mouse_event_position(e,window,bx,by));
                assert(ax==bx&&ay==by);++cases;
            }
        }
    };
    check();
    auto *renderer=SDL_CreateRenderer(w,-1,SDL_RENDERER_SOFTWARE);assert(renderer);
    check();assert(SDL_RenderSetLogicalSize(renderer,640,448)==0);check();
    assert(SDL_RenderSetLogicalSize(renderer,320,240)==0);check();
    SDL_DestroyRenderer(renderer);SDL_DestroyWindow(other);SDL_DestroyWindow(w);SDL_Quit();
    std::cout<<"SDL decoder parity "<<cases<<" cases\n";
}
