#include "desktop_pointer.hpp"
#include "input_dispatcher.hpp"
#include "ps2/native_video.hpp"
#include <array>
#include <cassert>
#include <cstdio>
#include <vector>

using namespace desktop_input;

int main() {
    unsigned checks=0;
    const auto check=[&](bool value){++checks;assert(value);};
    // SDL client and drawable sizes are deliberately not interchangeable.
    // Includes 4:3, 16:9, 21:9, Retina and rounded fractional DPI dimensions.
    for(const auto dimensions:{std::array{1440,1080,1440,1080},std::array{1920,1080,1920,1080},
        std::array{2520,1080,2520,1080},std::array{3440,1440,3440,1440},
        std::array{1920,1080,3840,2160},std::array{1537,865,2305,1297},std::array{960,720,1201,900}}) {
        const auto [cw,ch,dw,dh]=dimensions;
        for(bool wide:{false,true}) {
            PointerBridge bridge;
            bridge.publish_environment({true,true,wide,17,cw,ch,dw,dh});
            const auto fitted=ps2::native_video::fit(cw,ch,wide);
            const ClientViewport scene{fitted.x,fitted.y,fitted.width,fitted.height};
            for(auto space:{PointerSpace::source_scene,PointerSpace::native_canvas}) {
                Surface surface{SurfaceKind::menu,42,10,true,true,true};surface.space=space;
                bridge.publish(surface);
                const int left=space==PointerSpace::native_canvas?0:scene.x;
                const int top=space==PointerSpace::native_canvas?0:scene.y;
                const int width=space==PointerSpace::native_canvas?cw:scene.width;
                const int height=space==PointerSpace::native_canvas?ch:scene.height;
                for(int x:{-1,0,scene.x-1,scene.x,scene.x+scene.width-1,scene.x+scene.width,cw-1,cw})
                for(int y:{-1,0,scene.y-1,scene.y,scene.y+scene.height-1,scene.y+scene.height,ch-1,ch}) {
                    check(bridge.click_window(10,x,y,scene,17,false).owned);
                    PointerCommand command{};
                    const bool accepted=bridge.take(10,42,command);
                    const bool expected=x>=left && x<left+width && y>=top && y<top+height;
                    check(accepted==expected);
                    if(accepted) {
                        check(command.x==std::int64_t(x-left)*65536/width);
                        check(command.y==std::int64_t(y-top)*65536/height);
                    }
                }
                PointerCommand command{};
                check(bridge.click_window(10,cw/2,ch/2,scene,16,false).owned);
                check(!bridge.take(10,42,command)); // older host mapping cannot enter this epoch
                bridge.wheel_window(10,0,ch/2,scene,17,1);
                const bool inside=0>=left && 0<left+width && ch/2>=top && ch/2<top+height;
                check(bridge.take(10,42,command)==inside);
                if(inside)check(command.action==PointerAction::increment);
            }
        }
    }

    PointerBridge bridge;
    HostEnvironment env{true,true,true,31,1920,1080,3840,2160};
    const ClientViewport scene{240,0,1440,1080};
    Surface surface{SurfaceKind::menu,77,20,true,true,true};
    bridge.publish_environment(env);bridge.publish(surface);
    std::vector<PointerDispatch> pending;
    bridge.set_event_sink([&](const PointerDispatch &value){pending.push_back(value);});
    bridge.click_window(20,960,540,scene,31,false);check(pending.size()==1);
    check(pending.back().space==PointerSpace::source_scene);
    surface.space=PointerSpace::native_canvas;bridge.publish(surface);
    check(!bridge.submit(pending.back(),20)); // same generation is not the same coordinate owner
    surface.space=PointerSpace::source_scene;bridge.publish(surface);
    check(!bridge.submit(pending.back(),20)); // returning to the old space cannot resurrect it
    pending.clear();

    surface.space=PointerSpace::native_canvas;surface.drag_owner=91;
    surface.drag_regions[0]={5,{0,0,65536,65536}};bridge.publish(surface);
    bridge.click_window(20,50,540,scene,31,false);
    bridge.drag_window(20,1800,540,scene,31,true);
    check(pending.size()==2);
    surface.generation=78;surface.frame=21;bridge.publish(surface);
    for(const auto &dispatch:pending)check(bridge.submit(dispatch,21));
    PointerCommand command{};
    check(bridge.take(21,78,command));
    check(command.action==PointerAction::position && command.x==1800*65536/1920);
    check(!bridge.take(21,78,command));

    // Switching coordinate owner cancels capture, even with identical numeric
    // drag owner and regions. A delayed source command cannot become a UI drag.
    pending.clear();bridge.click_window(21,50,540,scene,31,false);
    surface.space=PointerSpace::source_scene;bridge.publish(surface);
    check(!bridge.submit(pending.front(),21));
    check(!bridge.drag_window(21,960,540,scene,31).owned);
    surface.space=PointerSpace::native_canvas;bridge.publish(surface);

    // A drawable-only DPI change retires old hits and queued commands while
    // retaining the client rectangle. New publication is required to resume.
    pending.clear();bridge.click_window(21,50,540,scene,31,false);
    ++env.viewport_revision;env.drawable_width=2880;env.drawable_height=1620;
    bridge.publish_environment(env);
    check(!bridge.submit(pending.front(),21));
    check(!bridge.take(21,78,command));
    bridge.publish(surface);pending.clear();
    bridge.click_window(21,1800,540,scene,32,false);
    check(pending.size()==1 && pending.front().viewport_revision==32);
    check(bridge.submit(pending.front(),21));check(bridge.take(21,78,command));
    check(command.x==1800*65536/1920); // no second DPI multiplication

    // Refuse changed dimensions even if a bad publisher forgets its revision.
    pending.clear();bridge.click_window(21,1800,540,scene,32,false);
    env.client_width=1921;bridge.publish_environment(env);
    check(!bridge.submit(pending.front(),21));
    bridge.publish(surface);pending.clear();
    bridge.click_window(21,100,100,scene,32,false);
    bridge.drag_window(21,-1,100,scene,32,true);
    check(!bridge.submit(pending.front(),21));

    // The production ordered action envelope retains the space and revision.
    bridge.clear();surface.drag_owner=0;surface.drag_regions={};bridge.publish(surface);
    at1_host_input::InputDispatcher actions;
    bridge.set_event_sink([&](const PointerDispatch &value){actions.pointer(value);});
    bridge.click_window(21,100,100,scene,32,false);
    actions.drain([&](const at1_host_input::RoutedAction &action){
        check(action.target==at1_host_input::Target::pointer);
        check(action.pointer.space==PointerSpace::native_canvas);
        check(bridge.submit(action.pointer,21));
    });
    check(bridge.take(21,78,command));

    env.drawable_height=0;bridge.publish_environment(env);bridge.publish(surface);
    pending.clear();bridge.set_event_sink([&](const PointerDispatch &value){pending.push_back(value);});
    bridge.click_window(21,100,100,scene,32,false);check(pending.empty());
    // An interior without a scene-wide camera is visible but grants no input
    // image. A legitimate click taken on A can still be consumed after it.
    PointerBridge field;
    field.publish_environment({true,true,true,33,1920,1080,1920,1080});
    field.reset_scene_timeline(2);
    Surface ground{SurfaceKind::menu,91,20,false,true}; ground.world_pick=true;
    field.shown_scene(2,20,false);
    field.publish(ground);
    check(field.click(20,100,100,false).owned);
    field.shown_scene(2,20,true);
    check(field.click(20,200,200,false).owned);
    check(field.take(20,91,command) && command.presented_frame==20 && command.x==100);
    check(!field.take(20,91,command));
    check(field.click(20,200,200,true).owned && field.take(20,91,command) && command.action==PointerAction::cancel);
    field.shown_scene(1,20,false); // stale callback cannot vouch for the camera
    field.click(20,200,200,false); check(!field.take(20,91,command));
    field.shown_scene(2,20,false); // expired acquisition actually re-shows A
    field.click(20,200,200,false); check(field.take(20,91,command) && command.presented_frame==20);
    field.shown_scene(2,21,false); // B visible before EE publishes its image
    field.shown_scene(2,20,true);  // late A must not change B's receipt
    field.click(21,300,300,false); check(!field.take(21,91,command));
    ground.frame=21;field.publish(ground);
    field.click(21,300,300,false); check(field.take(21,91,command) && command.presented_frame==21);
    field.shown_scene(2,21,true);
    ground.world_pick=false;field.publish(ground); // does not gate HUD/modal actions
    field.click(21,300,300,false); check(field.take(21,91,command));
    field.clear();field.reset_scene_timeline(3);
    ground.frame=20;ground.world_pick=true;field.publish(ground);
    field.shown_scene(2,21,true);
    field.shown_scene(3,20,false);
    field.click(20,400,400,false); check(field.take(20,91,command) && command.x==400);

    std::printf("pointer spaces PASS: %u checks, source/canvas, DPI, epochs, drag and shown field camera\n",checks);
}
