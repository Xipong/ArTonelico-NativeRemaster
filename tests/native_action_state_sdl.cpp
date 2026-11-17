#include "desktop_input.hpp"
namespace original_desktop_input { using namespace desktop_input; }
#define desktop_input original_desktop_input
#include "native_action_legacy_host.hpp"
#undef desktop_input
#include <cassert>
#include <iostream>

int main() {
    SDL_SetHint(SDL_HINT_VIDEODRIVER,"dummy");
    assert(SDL_Init(SDL_INIT_VIDEO|SDL_INIT_EVENTS)==0);
    auto *w=SDL_CreateWindow("button parity",0,0,640,448,0); assert(w);
    desktop_input::State current; original_desktop_input::State original;
    current.bind(w); original.bind(w); current.set_focus(true); original.set_focus(true);
    std::uint64_t seed=17,frame=0; unsigned samples=0;
    auto config=keymap::desktop_defaults();
    for(unsigned i=0;i<50000;++i) {
        seed=seed*6364136223846793005ull+1;
        const auto op=(seed>>32)%11;
        SDL_Event e{};
        if(op<4) {
            e.type=(op&1)?SDL_KEYUP:SDL_KEYDOWN;
            e.key.windowID=SDL_GetWindowID(w);
            e.key.keysym.scancode=(op<2)?SDL_SCANCODE_A:SDL_SCANCODE_B;
            e.key.repeat=(seed>>48)&1;
            const bool allowed=(seed>>49)&1;
            current.handle(e,allowed,false,frame); original.handle(e,allowed,false,frame);
        } else if(op==4) { current.suppress(); original.suppress(); }
        else if(op==5) { const bool focus=(seed>>51)&1; current.set_focus(focus);original.set_focus(focus); }
        else if(op==6) ++frame;
        else if(op==7) --frame;
        else if(op==8) frame=UINT64_MAX;
        else if(op==9) frame=0;
        else { // Wheel pulses through the unchanged host event adapter.
            e.type=SDL_MOUSEWHEEL;e.wheel.windowID=SDL_GetWindowID(w);e.wheel.y=(seed&1)?1:-1;
#if SDL_VERSION_ATLEAST(2,26,0)
            e.wheel.mouseX=320;e.wheel.mouseY=224;
#endif
            current.handle(e,true,false,frame);original.handle(e,true,false,frame);
        }
        { const auto x=current.sample(frame),y=original.sample(frame);assert(x==y);
            assert(desktop_input::buttons(config,x)==original_desktop_input::buttons(config,y));
            const auto actions=desktop_input::resolve_actions(config,x);
            for(int action=0;action<keymap::ActionCount;++action)
                assert(actions.down.test(action)==original_desktop_input::action_down(config,y,action));
            ++samples; }
        { const auto x=current.sample(frame),y=original.sample(frame);assert(x==y);
            assert(desktop_input::buttons(config,x)==original_desktop_input::buttons(config,y));
            const auto actions=desktop_input::resolve_actions(config,x);
            for(int action=0;action<keymap::ActionCount;++action)
                assert(actions.down.test(action)==original_desktop_input::action_down(config,y,action));
            ++samples; }
    }
    // Keep semantic dialogue validation outside the value component. Compare
    // the original and refactored host on the same source-owned surface.
    for (bool cancel : {false,true}) for (int fault=0;fault<5;++fault) {
        desktop_input::State a; original_desktop_input::State b;
        a.bind(w);b.bind(w);a.set_focus(true);b.set_focus(true);
        a.publish_environment(false,false,true);b.publish_environment(false,false,true);
        auto &bridge=desktop_input::pointer_bridge();
        bridge.publish({desktop_input::SurfaceKind::dialogue,7,10,true,true});
        SDL_Event e{};e.type=SDL_MOUSEBUTTONDOWN;e.button.windowID=SDL_GetWindowID(w);
        e.button.button=cancel?SDL_BUTTON_RIGHT:SDL_BUTTON_LEFT;e.button.x=320;e.button.y=224;
        a.handle(e,true,false,10);b.handle(e,true,false,10);
        e.type=SDL_MOUSEBUTTONUP;a.handle(e,true,false,10);b.handle(e,true,false,10);
        if(fault==1)bridge.publish({desktop_input::SurfaceKind::dialogue,8,10,true,true});
        if(fault==2)bridge.publish({desktop_input::SurfaceKind::dialogue,7,10,false,false});
        if(fault==3)bridge.publish({desktop_input::SurfaceKind::menu,7,10,true,true});
        const auto f=fault==4?13:10;
        auto x=a.sample(f),y=b.sample(f);assert(x==y);
        assert(desktop_input::buttons(config,x)==original_desktop_input::buttons(config,y));
        assert(x.test(cancel?desktop_input::kPointerCancel:desktop_input::kPointerConfirm)==(fault==0));
        assert(a.sample(f)==b.sample(f));
        assert(a.sample(f+1)==b.sample(f+1));
        assert(a.sample(f+1).none());
    }
    SDL_DestroyWindow(w);SDL_Quit();
    std::cout<<"actual SDL action parity "<<samples<<" samples\n";
}
