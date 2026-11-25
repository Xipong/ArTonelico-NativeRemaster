#include "desktop_input.hpp"
namespace original_desktop_input { using namespace desktop_input; }
#define desktop_input original_desktop_input
#include "native_button_legacy_host.hpp"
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
        assert(current.sample(frame)==original.sample(frame));++samples;
        assert(current.sample(frame)==original.sample(frame));++samples;
    }
    // Keep semantic dialogue validation outside the value component. Compare
    // the original and refactored host on the same source-owned surface.
    for (bool cancel : {false,true}) for (int fault=0;fault<5;++fault) {
        // Each host owns the process-global bridge in turn. Interleaving the
        // legacy and current viewport publications revokes the other's lease.
        const auto observe=[&]<class State>() {
            State state;
            state.bind(w);state.set_focus(true);state.publish_environment(false,true);
            auto &bridge=desktop_input::pointer_bridge();
            bridge.publish({desktop_input::SurfaceKind::dialogue,7,10,true,true});
            SDL_Event e{};e.type=SDL_MOUSEBUTTONDOWN;e.button.windowID=SDL_GetWindowID(w);
            e.button.button=cancel?SDL_BUTTON_RIGHT:SDL_BUTTON_LEFT;e.button.x=320;e.button.y=224;
            state.handle(e,true,false,10);
            e.type=SDL_MOUSEBUTTONUP;state.handle(e,true,false,10);
            if(fault==1)bridge.publish({desktop_input::SurfaceKind::dialogue,8,10,true,true});
            if(fault==2)bridge.publish({desktop_input::SurfaceKind::dialogue,7,10,false,false});
            if(fault==3)bridge.publish({desktop_input::SurfaceKind::menu,7,10,true,true});
            const auto f=fault==4?13:10;
            return std::array{state.sample(f),state.sample(f),state.sample(f+1),state.sample(f+1)};
        };
        const auto current_samples=observe.operator()<desktop_input::State>();
        const auto original_samples=observe.operator()<original_desktop_input::State>();
        assert(current_samples==original_samples);
        assert(current_samples[0].test(cancel?desktop_input::kPointerCancel:desktop_input::kPointerConfirm)==(fault==0));
        assert(current_samples[2].none() && current_samples[3].none());
    }
    SDL_DestroyWindow(w);SDL_Quit();
    std::cout<<"actual SDL lifecycle parity "<<samples<<" samples\n";
}
