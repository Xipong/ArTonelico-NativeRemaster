#pragma once
// SDL queue -> production State -> production InputDispatcher -> pointer
// mailbox. The route's own game consumer must verify the resulting effect.
// Dummy video isolates this executable from the OS desktop.
#include "at1_host_input.hpp"
#include <stdexcept>
#include <string_view>
#include <vector>

namespace mouse_route {
class Driver {
public:
    Driver(std::uint64_t &frame, int width=1280, int height=720)
        : frame_(frame) {
        require(SDL_setenv("SDL_VIDEODRIVER","dummy",1)==0,"dummy SDL environment");
        require(SDL_Init(SDL_INIT_VIDEO)==0,SDL_GetError());
        require(std::string_view(SDL_GetCurrentVideoDriver())=="dummy","unexpected SDL backend");
        window_=SDL_CreateWindow("mouse route",0,0,width,height,SDL_WINDOW_HIDDEN);
        require(window_!=nullptr,SDL_GetError());
        state_.bind(window_);
        keys_.inputs[keymap::Square]={keymap::kMouseLeft};
        keys_.inputs[keymap::Triangle]={keymap::kMouseRight};
        keys_.inputs[keymap::Cross]={keymap::kWheelDown};
        keys_.inputs[keymap::Circle]={keymap::kWheelUp};
        at1_host_input::connect_desktop(state_,keys_,dispatcher_);
        focus(true);
    }
    Driver(const Driver&)=delete;
    Driver& operator=(const Driver&)=delete;
    ~Driver() {
        desktop_input::pointer_bridge().set_event_sink({});
        state_.set_event_sink({});
        desktop_input::pointer_bridge().clear();
        SDL_DestroyWindow(window_);
        SDL_Quit();
    }
    void publish(bool wide) {
        wide_=wide;
        state_.publish_environment(wide_,true);
    }
    void focus(bool focused) {
        SDL_Event e{};
        e.type=SDL_WINDOWEVENT;
        e.window.windowID=id();
        e.window.event=focused?SDL_WINDOWEVENT_FOCUS_GAINED:SDL_WINDOWEVENT_FOCUS_LOST;
        queue(e);
        poll();
    }
    void resize(int width,int height) {
        SDL_SetWindowSize(window_,width,height);
        SDL_Event e{};
        e.type=SDL_WINDOWEVENT;
        e.window.windowID=id();
        e.window.event=SDL_WINDOWEVENT_SIZE_CHANGED;
        e.window.data1=width;e.window.data2=height;
        queue(e);
        poll();
    }
    void button(int x,int y,bool down,Uint8 button=SDL_BUTTON_LEFT,Uint32 window=0) {
        SDL_Event e{};
        e.type=down?SDL_MOUSEBUTTONDOWN:SDL_MOUSEBUTTONUP;
        e.button.windowID=window?window:id();
        e.button.x=x;e.button.y=y;e.button.button=button;
        e.button.state=down?SDL_PRESSED:SDL_RELEASED;
        queue(e);
    }
    void click(int x,int y,Uint8 button_id=SDL_BUTTON_LEFT) {
        button(x,y,true,button_id);button(x,y,false,button_id);poll();
    }
    void motion(int x,int y,bool held=false) {
        SDL_Event e{};
        e.type=SDL_MOUSEMOTION;e.motion.windowID=id();
        e.motion.x=x;e.motion.y=y;e.motion.xrel=1;
        e.motion.state=held?SDL_BUTTON_LMASK:0;
        queue(e);poll();
    }
    void wheel(int x,int y,int direction,Uint32 convention=SDL_MOUSEWHEEL_NORMAL) {
        SDL_Event e{};
        e.type=SDL_MOUSEWHEEL;e.wheel.windowID=id();
        e.wheel.mouseX=x;e.wheel.mouseY=y;e.wheel.y=direction;e.wheel.direction=convention;
        queue(e);poll();
    }
    void poll() {
        SDL_Event e{};
        while(SDL_PollEvent(&e)) {
            if (!state_.owns(e)) continue;
            state_.validate_pointer_pulses(frame_);
            state_.handle(e,true,wide_,frame_);
            if(e.type==SDL_WINDOWEVENT && e.window.event==SDL_WINDOWEVENT_FOCUS_LOST)
                dispatcher_.revoke_gameplay();
            dispatcher_.dispatch({
                [](const at1_host_input::RoutedAction &) {require(false,"mouse leaked into host menu");},
                [&](const desktop_input::PointerDispatch &command) {
                    return desktop_input::pointer_bridge().submit(command,frame_);
                },
                [](at1::input::Source,unsigned){},
                [&](const at1::input::Event &event){game_events.push_back(event);},
                [](at1::input::Source,unsigned){}
            });
        }
    }
    Uint32 id()const{return SDL_GetWindowID(window_);}
    std::vector<at1::input::Event> game_events;
private:
    static void require(bool ok,const char *reason) {
        if(!ok)throw std::runtime_error(reason);
    }
    static void queue(SDL_Event &e){require(SDL_PushEvent(&e)==1,SDL_GetError());}
    std::uint64_t &frame_;
    SDL_Window *window_{};
    bool wide_{};
    desktop_input::State state_;
    keymap::Config keys_=keymap::defaults();
    at1_host_input::InputDispatcher dispatcher_;
};
}
