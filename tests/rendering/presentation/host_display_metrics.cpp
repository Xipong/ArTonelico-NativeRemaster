// Actual SDL client events, State publication and production window resize
// callback. Only drawable-size acquisition is controlled to model DPI changes
// that SDL's dummy display cannot generate on its own.
#include <SDL.h>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

std::array<int,2> drawable{1600,900};
void measured_drawable_size(SDL_Window *,int *width,int *height) {
    *width=drawable[0];*height=drawable[1];
}
#define SDL_GetWindowSizeInPixels measured_drawable_size
#include "desktop_input.hpp"
#undef SDL_GetWindowSizeInPixels
#include "input_dispatcher.hpp"

bool g_gpu_present=true;
namespace ps2 {
std::vector<std::array<unsigned,2>> resized;
std::vector<at1::ui_coordinates::DisplayMetrics> before_resize;
void resize_window(std::uint32_t width,std::uint32_t height) {
    resized.push_back({width,height});
    before_resize.push_back(at1::window_ui::display());
}
}

int main() {
    using namespace desktop_input;
    SDL_SetHint(SDL_HINT_VIDEODRIVER,"dummy");
    assert(SDL_Init(SDL_INIT_VIDEO)==0);
    auto *window=SDL_CreateWindow("NO GAME display metrics",0,0,1280,720,0);
    assert(window);
    State state;state.bind(window);state.set_focus(true);
    /*RESIZE_WIRING*/
    const auto before_initial=at1::window_ui::display();
    state.publish_environment(false,true);
    auto &bridge=pointer_bridge();
    const auto first=bridge.environment();
    assert(first.client_width==1280 && first.client_height==720 && first.drawable_width==1600 && first.drawable_height==900);
    assert(first.viewport_revision);
    auto metrics=at1::window_ui::display();
    assert(metrics.client_width==1280 && metrics.client_height==720 && metrics.drawable_width==1600 && metrics.drawable_height==900);
    assert(metrics.revision==first.viewport_revision);
    assert(at1::window_ui::space().width==1920 && at1::window_ui::space().height==1080);
    assert(ps2::resized.size()==1 && ps2::resized.back()==(std::array<unsigned,2>{1600,900}));
    assert(ps2::before_resize.back()==before_initial); // resize precedes geometry publication
    state.publish_environment(false,true);
    assert(bridge.environment().viewport_revision==first.viewport_revision && ps2::resized.size()==1);

    constexpr std::uint64_t frame=10,generation=77;
    Surface surface{SurfaceKind::menu,generation,frame,true,true,true};
    at1_host_input::InputDispatcher actions;
    bridge.set_event_sink([&](const PointerDispatch &dispatch){actions.pointer(dispatch);});
    const auto drain=[&](bool expected=true){
        actions.drain([&](const at1_host_input::RoutedAction &action){assert(bridge.submit(action.pointer,frame)==expected);});
    };
    const auto mouse=[&](Uint32 kind,int x,int y) {
        SDL_Event event{};event.type=kind;
        if(kind==SDL_MOUSEMOTION) {
            event.motion.windowID=SDL_GetWindowID(window);event.motion.x=x;event.motion.y=y;event.motion.state=SDL_BUTTON_LMASK;
        } else {
            event.button.windowID=SDL_GetWindowID(window);event.button.button=SDL_BUTTON_LEFT;event.button.x=x;event.button.y=y;
        }
        state.handle(event,true,false,frame);
    };
    PointerCommand command{};
    bridge.publish(surface);
    mouse(SDL_MOUSEBUTTONDOWN,50,360);drain();
    assert(!bridge.take(frame,generation,command)); // original 4:3 scene excludes the side bar
    mouse(SDL_MOUSEBUTTONUP,50,360);
    surface.space=PointerSpace::native_canvas;bridge.publish(surface);
    mouse(SDL_MOUSEBUTTONDOWN,50,360);drain();
    assert(bridge.take(frame,generation,command));
    assert(command.x==50*65536/1280 && command.y==32768);
    mouse(SDL_MOUSEBUTTONUP,50,360);
    SDL_Event wheel{};wheel.type=SDL_MOUSEWHEEL;wheel.wheel.windowID=SDL_GetWindowID(window);
    wheel.wheel.mouseX=50;wheel.wheel.mouseY=360;wheel.wheel.y=-1;
    state.handle(wheel,true,false,frame);drain();
    assert(bridge.take(frame,generation,command) && command.action==PointerAction::decrement);

    surface.drag_owner=9;surface.drag_regions[0]={4,{0,0,65536,65536}};bridge.publish(surface);
    mouse(SDL_MOUSEBUTTONDOWN,50,360);mouse(SDL_MOUSEMOTION,1200,360);mouse(SDL_MOUSEBUTTONUP,1200,360);drain();
    assert(bridge.take(frame,generation,command));
    assert(command.action==PointerAction::position && command.x==1200*65536/1280);
    assert(!bridge.take(frame,generation,command));

    // Same client dimensions, different backing pixels: exactly one resize,
    // shared new revision, old queued click invalidated before it can dispatch.
    mouse(SDL_MOUSEBUTTONDOWN,50,360);
    drawable={2560,1440};state.publish_environment(false,true);
    const auto dpi=bridge.environment();metrics=at1::window_ui::display();
    assert(dpi.viewport_revision==first.viewport_revision+1 && dpi.client_width==1280 && dpi.client_height==720);
    assert(metrics.revision==dpi.viewport_revision && metrics.drawable_width==2560 && metrics.drawable_height==1440);
    assert(ps2::resized.size()==2 && ps2::resized.back()==(std::array<unsigned,2>{2560,1440}));
    assert(ps2::before_resize.back().revision==first.viewport_revision);
    drain(false);assert(!bridge.take(frame,generation,command));
    mouse(SDL_MOUSEBUTTONUP,50,360);bridge.publish(surface);
    mouse(SDL_MOUSEBUTTONDOWN,50,360);mouse(SDL_MOUSEBUTTONUP,50,360);drain();
    assert(bridge.take(frame,generation,command) && command.x==50*65536/1280);

    // Client-only change also invalidates layout, without a redundant device
    // resize. An odd drawable aspect is preserved without a fake 16:9 clamp.
    SDL_SetWindowSize(window,1281,721);state.publish_environment(false,true);
    const auto client=bridge.environment();
    assert(client.viewport_revision==dpi.viewport_revision+1 && client.client_width==1281 && client.client_height==721);
    assert(ps2::resized.size()==2 && at1::window_ui::space().width==1920);
    drawable={2561,1441};state.publish_environment(false,true);
    const auto odd=at1::window_ui::space();
    assert(std::abs(odd.width-1080.0*2561/1441)<1e-12);
    assert(odd.display.client_width==1281 && odd.display.client_height==721);
    assert(odd.display.revision==bridge.environment().viewport_revision && ps2::resized.size()==3);

    // Loss+gain and host-menu suppression are observable even if the EE never
    // sampled the intermediate unavailable state. Both publications share the
    // new token immediately, while an unchanged later geometry poll preserves it.
    surface.drag_owner=0;surface.drag_regions={};
    for(unsigned boundary=0;boundary<3;++boundary) {
        state.publish_environment(false,true);bridge.publish(surface);
        const auto before=bridge.environment();
        at1::window_ui::commit_presented({at1::window_ui::PresentTicket{},at1::window_ui::PresentTicket{frame,before.viewport_revision,99}},true);
        mouse(SDL_MOUSEBUTTONDOWN,50,360);
        assert(at1::window_ui::presented(frame,before.viewport_revision,99));
        if(boundary==0) {
            state.set_focus(false);
            assert(!bridge.environment().focused);
            assert(bridge.environment().viewport_revision>before.viewport_revision);
            assert(!at1::window_ui::presented(frame,before.viewport_revision,99));
            state.set_focus(true);
        } else if(boundary==1)state.suppress();
        else state.publish_environment(false,false);
        assert(bridge.environment().viewport_revision>before.viewport_revision);
        assert(at1::window_ui::display().revision==bridge.environment().viewport_revision);
        assert(!at1::window_ui::presented(frame,before.viewport_revision,99));
        state.publish_environment(false,true);
        const auto resumed=bridge.environment();
        assert(resumed.focused&&resumed.viewport_revision>before.viewport_revision);
        assert(resumed.client_width==before.client_width&&resumed.drawable_width==before.drawable_width);
        state.set_focus(true);state.publish_environment(false,true);
        assert(bridge.environment().viewport_revision==resumed.viewport_revision);
        drain(false);assert(!bridge.take(frame,generation,command));
        mouse(SDL_MOUSEBUTTONUP,50,360);
        bridge.publish(surface);mouse(SDL_MOUSEBUTTONDOWN,50,360);mouse(SDL_MOUSEBUTTONUP,50,360);drain();
        assert(bridge.take(frame,generation,command));
    }

    // Rendering metrics remain available without input focus. A minimized or
    // invalid drawable cannot admit a native pointer surface or resize to zero.
    state.set_focus(false);state.publish_environment(false,true);
    assert(!bridge.environment().focused && at1::ui_coordinates::valid(at1::window_ui::space()));
    drawable={0,0};state.publish_environment(false,true);
    assert(!at1::ui_coordinates::valid(at1::window_ui::space()) && ps2::resized.size()==3);
    bridge.set_event_sink({});SDL_DestroyWindow(window);SDL_Quit();
    std::puts("host display metrics PASS: real SDL events, whole-window canvas, source bars, DPI resize, focus/menu revocation and shared epochs");
}
