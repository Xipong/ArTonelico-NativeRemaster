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
    // A real field click retains the displayed source through the EE ACK
    // race. An interior waits for an original before it can authorize a pick.
    PointerBridge field;
    field.publish_environment({true,true,true,33,1920,1080,1920,1080});
    field.reset_scene_timeline(2);
    Surface ground{SurfaceKind::menu,91,20,false,true}; ground.scene_pointer=ScenePointer::field;
    field.shown_scene(2,20,false);
    field.publish(ground);
    check(field.click(20,100,100,false).owned);
    field.shown_optional_scene(2,20,true,{},21);
    check(field.take(20,91,command) && command.presented_frame==20 && command.x==100);
    check(field.click(20,200,200,false).owned);
    check(!field.take(20,91,command));
    check(field.click(20,200,200,true).owned && field.take(20,91,command) && command.action==PointerAction::cancel);
    field.shown_scene(2,20,false); // expired acquisition actually re-shows A
    field.click(20,200,200,false); check(field.take(20,91,command) && command.presented_frame==20);
    field.shown_scene(2,21,false); // B visible before EE publishes its image
    field.shown_scene(2,20,true);  // late A must not change B's receipt
    std::vector<PointerDispatch> field_events;
    field.set_event_sink([&](const PointerDispatch &event){field_events.push_back(event);});
    field.click(21,300,300,false);
    check(field_events.size()==1 && field.submit(field_events.back(),21) && !field.take(21,91,command));
    ground.frame=21;field.publish(ground);
    check(field.take(21,91,command) && command.presented_frame==21 && command.frame==21 && command.x==300);
    field.set_event_sink({});
    field.shown_optional_scene(2,21,true,{},23);
    field.click(21,330,330,false);
    field.click(21,340,340,false); // only the latest walk intent can run
    check(!field.take(21,91,command));
    field.shown_scene(1,23,false); // stale timeline does not settle it
    check(!field.take(22,91,command));
    field.shown_scene(2,22,false); // another original is not the right camera
    ground.frame=22;field.publish(ground);
    check(!field.take(22,91,command));
    field.shown_scene(2,23,false);
    ground.frame=23;field.publish(ground);
    check(field.take(23,91,command) && command.frame==21 && command.presented_frame==23 &&
          command.world_left_frame==21 && command.x==340);
    check(!field.take(23,91,command));
    field.shown_optional_scene(2,23,true,{},26);
    field_events.clear();
    field.set_event_sink([&](const PointerDispatch &event){field_events.push_back(event);});
    field.click(23,341,341,false);
    check(field_events.size()==1 && field.submit(field_events.front(),23) && !field.take(23,91,command));
    field.click(23,341,341,true);
    check(field_events.size()==2 && !field.submit(field_events.front(),23) && field.submit(field_events.back(),23));
    check(field.take(23,91,command) && command.action==PointerAction::cancel);
    check(!field.take(23,91,command));
    field.set_event_sink({});
    field.click(23,345,345,false);
    field.shown_scene(2,26,false);
    ground.frame=26;field.publish(ground);
    check(field.take(26,91,command) && command.presented_frame==26 && command.world_left_frame==23 &&
          command.x==345); // the exact right original can settle the third tick
    field.shown_optional_scene(2,26,true); // no world camera endpoints supplied
    field.click(26,350,350,false);
    check(!field.take(26,91,command));
    field.click(30,350,350,true); // stalled renderer still allows stop
    check(field.take(30,91,command) && command.action==PointerAction::cancel);
    field.shown_scene(2,31,false);
    field.click(31,351,351,false); // exact new original outran an expired EE surface
    check(!field.take(31,91,command));
    ground.frame=31;field.publish(ground);
    check(field.take(31,91,command) && command.presented_frame==31 && command.x==351);
    field.shown_optional_scene(2,31,true,{},33);
    field.click(31,346,346,false);
    field.shown_scene(2,34,false); // a newer original cannot settle the missed right frame
    ground.frame=34;field.publish(ground);
    check(!field.take(34,91,command));
    field.shown_optional_scene(2,34,true);
    ground.scene_pointer=ScenePointer::none;field.publish(ground); // does not gate HUD/modal actions
    field.click(34,300,300,false); check(field.take(34,91,command));
    field.clear();field.reset_scene_timeline(3);
    ground.frame=20;ground.scene_pointer=ScenePointer::field;field.publish(ground);
    field.shown_scene(2,21,true);
    field.shown_scene(3,20,false);
    field.click(20,400,400,false); check(field.take(20,91,command) && command.x==400);

    const ClientViewport field_picture{240,0,1440,1080};
    field.click_window(20,25,540,field_picture,33,false);
    check(!field.take(20,91,command));
    field.click_window(20,25,540,field_picture,32,true);
    check(!field.take(20,91,command)); // a stale viewport cannot stop a live route
    field.click_window(20,-1,540,field_picture,33,true);
    check(!field.take(20,91,command)); // outside the client window
    field.click_window(21,25,540,field_picture,33,true);
    check(field.take(21,91,command) && command.action==PointerAction::cancel);
    field.publish_environment({true,false,true,33,1920,1080,1920,1080});
    field.click_window(21,25,540,field_picture,33,true);
    check(!field.take(21,91,command));

    PointerBridge battle;
    battle.publish_environment({true,true,true,34,1920,1080,1920,1080});
    battle.reset_scene_timeline(4);
    Surface ring{SurfaceKind::menu,92,40,false,false,true};
    ring.scene_pointer=ScenePointer::battle_commands;
    battle.shown_scene(4,40,false);
    battle.publish(ring);
    battle.shown_scene(4,41,false); // the visible frame reaches SDL before the EE surface
    battle.click(41,210,310,false);
    battle.wheel(41,280,360,1);
    check(!battle.take(41,92,command));
    ring.frame=41;battle.publish(ring);
    check(battle.take(42,92,command) && command.presented_frame==41 && command.action==PointerAction::activate);
    check(battle.take(42,92,command) && command.presented_frame==41 && command.action==PointerAction::increment);
    battle.shown_optional_scene(4,41,true,{},42);
    battle.click(42,210,310,false);
    battle.wheel(42,280,360,1);
    check(!battle.take(42,92,command)); // a mixed world has no proven command hit
    Surface targets{SurfaceKind::menu,93,42,false,true,true};
    targets.scene_pointer=ScenePointer::battle_targets;
    battle.shown_scene(4,42,false);battle.publish(targets);
    battle.shown_optional_scene(4,42,true,{},43);
    battle.click(43,210,310,false);
    battle.wheel(43,280,360,1);
    check(battle.take(43,93,command) && command.action==PointerAction::increment);
    battle.click(43,210,310,true);
    check(battle.take(43,93,command) && command.action==PointerAction::cancel);
    battle.shown_scene(4,43,false); // an original can accept a target
    battle.click(43,210,310,false);
    check(!battle.take(43,93,command));
    targets.frame=43;battle.publish(targets);
    check(battle.take(43,93,command) && command.presented_frame==43 && command.action==PointerAction::activate);

    // Controlled renderer receipts exercise the real host transport. Source
    // roster authentication and semantic actions have separate integration
    // witnesses; this boundary must retain the exact displayed image, while
    // keeping the physical input event's two-frame consumption limit.
    for(const auto dimensions:{std::array{1920,1080,3840,2160},std::array{1920,1200,1920,1200},
                               std::array{2520,1080,3780,1620}}) {
        const auto [cw,ch,dw,dh]=dimensions;
        PointerBridge ui;
        HostEnvironment context{true,true,true,45,cw,ch,dw,dh};
        const ClientViewport fitted{0,0,cw,ch};
        const double scale=(4./3.)*ch/cw;
        auto authored=std::make_shared<PresentedGeometry>();
        authored->identity={100,90,45,101,7};authored->image=200;
        authored->actions_revision=301;authored->actions=std::make_shared<const unsigned>(17);
        authored->left=(1.-scale)*32768.;authored->width=scale*65536.;authored->height=65536.;
        authored->count=1;
        authored->bounds[0]={authored->left+100*authored->width/640.,100*65536./448.,
                             authored->left+180*authored->width/640.,150*65536./448.};
        const GeometryReceipt a=authored;
        const auto &r=a->bounds[0];
        const int px=int((r.left+r.right)*cw/(2*65536.));
        const int py=int((r.top+r.bottom)*ch/(2*65536.));
        Surface menu_image{SurfaceKind::menu,90,100,true,true,true};
        ui.publish_environment(context);ui.reset_scene_timeline(7);ui.publish(menu_image,a);
        ui.click_window(100,px,py,fitted,45,false);check(!ui.take(100,90,command)); // no successful image yet
        ui.shown_scene(7,100,false,a,3);ui.publish(menu_image,a);
        ui.click_window(100,px,py,fitted,45,false);
        check(ui.take(100,90,command) && command.presented_frame==100);
        check(command.x==std::int64_t(px)*65536/cw && command.y==std::int64_t(py)*65536/ch);
        ui.click_window(100,0,0,fitted,45,false);check(!ui.take(100,90,command)); // displayed bounds own admission
        auto obsolete=std::make_shared<PresentedGeometry>(*a);
        ++obsolete->identity.epoch;
        ui.shown_optional_scene(7,100,true,obsolete);
        ui.click_window(104,px,py,fitted,45,false);
        check(!ui.take(104,90,command)); // playout does not authorize stale geometry
        ui.shown_scene(7,100,false,a,3);

        // No newly displayed image, even after the small source-history ring
        // has turned over. This is the host state after skipped/failed Present.
        for(std::uint64_t now=105;now<=110;++now) {
            check(ui.image_current(a) && ui.image_fresh(now,100));
            ui.click_window(now,px,py,fitted,45,false);
            check(ui.take(now,90,command) && command.presented_frame==100 && command.frame==now);
        }
        auto unchanged=std::make_shared<PresentedGeometry>(*a);
        unchanged->identity.source=101;unchanged->identity.serial=102;unchanged->image=201;
        unchanged->actions=std::make_shared<const unsigned>(17);
        check(same_visible_ui(a,unchanged));
        ui.shown_optional_scene(7,100,true,unchanged);
        check(ui.image_current(a) && ui.image_fresh(111,100));
        ui.click_window(111,px,py,fitted,45,false);
        check(ui.take(111,90,command) && command.presented_frame==100); // optional frame creates no source ACK
        menu_image.scene_pointer=ScenePointer::field;ui.publish(menu_image,a);
        ui.click_window(111,px,py,fitted,45,false);check(!ui.take(111,90,command)); // unchanged UI proves no world camera
        menu_image.scene_pointer=ScenePointer::none;ui.publish(menu_image,a);

        for(unsigned fault=0;fault<7;++fault) {
            auto changed=std::make_shared<PresentedGeometry>(*unchanged);
            if(fault==0)++changed->actions_revision;
            if(fault==1)++changed->bounds[0].left;
            if(fault==2)++changed->identity.owner;
            if(fault==3)++changed->identity.epoch;
            if(fault==4)++changed->identity.viewport;
            if(fault==5)changed->actions_revision=0;
            if(fault==6)--changed->width;
            check(!same_visible_ui(a,changed));
            ui.shown_optional_scene(7,101,true,changed);
            check(!ui.image_current(a) && !ui.image_fresh(112,100));
            ui.click_window(112,px,py,fitted,45,false);check(!ui.take(112,90,command));
        }
        ui.shown_optional_scene(7,100,true,{});
        check(!ui.image_current(a));
        ui.shown_optional_scene(7,100,false,a);
        ui.shown_optional_scene(6,101,true,{}); // stale timeline cannot replace the selected color
        check(ui.image_current(a));
        ui.click_window(120,px,py,fitted,45,false);
        check(!ui.take(123,90,command)); // retained image does not extend the event lifetime

        ui.click_window(124,px,py,fitted,45,false);ui.forget_scene();
        check(!ui.image_current(a) && !ui.take(124,90,command));
        ui.publish(menu_image,a); // re-publishing source metadata cannot recover a lost GPU image
        ui.click_window(124,px,py,fitted,45,false);check(!ui.take(124,90,command));
        ui.shown_scene(7,100,false,a);ui.publish(menu_image,a);
        ui.click_window(124,px,py,fitted,45,false);check(ui.take(124,90,command));
        ++context.viewport_revision;context.drawable_width+=2;ui.publish_environment(context);
        check(!ui.image_current(a));
        ui.publish(menu_image,a);ui.click_window(125,px,py,fitted,46,false);
        check(!ui.take(125,90,command)); // a receipt from the preceding DPI/viewport is not reusable
    }

    std::printf("pointer spaces PASS: %u checks, source/canvas, DPI, epochs, drag, held UI and shown field camera\n",checks);
}
