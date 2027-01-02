#include "at1_ui_coordinates.hpp"
#include "desktop_pointer.hpp"
#include "input_dispatcher.hpp"
#include "ps2/native_video.hpp"
#include <array>
#include <cassert>
#include <cstdio>
#include <limits>
#include <vector>

using namespace desktop_input;

int main() {
    unsigned checks=0;
    const auto check=[&](bool value){++checks;assert(value);};
    namespace ui=at1::ui_coordinates::source;
    const auto full=ui::RowStack::make(34,50,191,26,26,3);
    const auto art=ui::RowStack::make(34,50,191,25,26,3);
    check(full && art && full->row(1)==ui::Rect{34,76,225,102});
    check(ui::contains(full->row(0),{34,75}) && !ui::contains(art->row(0),{34,75}));
    check(!ui::contains(full->row(0),{225,50}) && !ui::contains(full->row(0),{34,76}));
    check(full->row(-1)==ui::Rect{} && full->row(3)==ui::Rect{});
    const auto edge=ui::RowStack::make(449,370,191,26,26,3);
    check(edge && edge->row(2)==ui::Rect{449,422,640,448});
    check(!ui::RowStack::make(450,370,191,26,26,3) && !ui::RowStack::make(449,371,191,26,26,3));
    check(!ui::RowStack::make(0,0,20,20,19,3) && !ui::RowStack::make(-1,0,20,20,20,3));
    check(!ui::RowStack::make(640,448,1,1,std::numeric_limits<int>::max(),std::numeric_limits<int>::max()));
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
    surface.space=PointerSpace::native_canvas;bridge.publish(surface);
    check(!bridge.submit(pending.back(),20)); // same generation is not the same coordinate owner
    surface.space=PointerSpace::source_scene;bridge.publish(surface);
    check(!bridge.submit(pending.back(),20)); // returning to the old space cannot resurrect it
    pending.clear();

    // Reusing a published generation cannot revive an outstanding activation.
    bridge.click_window(20,960,540,scene,31,false);
    const auto old_click=pending.back();
    ++surface.generation;bridge.publish(surface);
    --surface.generation;bridge.publish(surface);
    check(!bridge.submit(old_click,20));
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

    // A release may still be in the host dispatcher or already in the EE queue.
    // Recreating an identical slider must never deliver that old gesture.
    const auto original = surface;
    for (bool deferred : {false, true}) {
        for (bool change_owner : {false, true}) {
            pending.clear();
            bridge.click(21, 100, 100, false);
            bridge.drag(21, 200, 200, true);
            check(pending.size() == 2);
            if (!deferred) check(bridge.submit(pending.back(), 21));
            if (change_owner) ++surface.drag_owner;
            else ++surface.drag_regions[0].bounds[0];
            bridge.publish(surface);
            surface = original;
            bridge.publish(surface);
            if (deferred) check(!bridge.submit(pending.back(), 21));
            check(!bridge.take(21, surface.generation, command));
            bridge.click(21, 110, 110, false);
            check(bridge.submit(pending.back(), 21));
            check(bridge.take(21, surface.generation, command) && command.target == 5);
        }
    }

    // A new physical drag supersedes a release still waiting for an EE read.
    bridge.click(21, 100, 100, false);
    bridge.drag(21, 200, 200, true);
    check(bridge.submit(pending.back(), 21));
    bridge.click(21, 300, 300, false);
    check(!bridge.take(21, surface.generation, command));
    check(bridge.submit(pending.back(), 21));
    check(bridge.take(21, surface.generation, command) && command.x == 300);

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
    check(pending.size()==1);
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

    // The ordered dispatcher delivers the displayed native-canvas coordinates.
    bridge.clear();surface.drag_owner=0;surface.drag_regions={};bridge.publish(surface);
    at1_host_input::InputDispatcher actions;
    bridge.set_event_sink([&](const PointerDispatch &value){actions.pointer(value);});
    bridge.click_window(21,100,100,scene,32,false);
    actions.drain([&](const at1_host_input::RoutedAction &action){
        check(action.target==at1_host_input::Target::pointer);
        check(bridge.submit(action.pointer,21));
    });
    check(bridge.take(21,78,command));
    check(command.x==100*65536/1921 && command.y==100*65536/1080);

    // Click supersedes undelivered hover, while later movement cannot evict
    // the click. Native-canvas coordinates include the source letterbox.
    surface.can_hover=true;
    bridge.publish(surface);
    // Hover updates the row under the cursor without taking the button legends
    // away from a controller. An accepted click does switch the legends.
    unsigned pointer_activity=0;
    const at1_host_input::InputDispatcher::Sinks sinks{
        [&](const PointerDispatch &p){return bridge.submit(p,21);},{},{},
        [&](auto source,unsigned port){
            check(source==at1_host_input::Source::pointer && port==0);
            ++pointer_activity;
        }};
    bridge.hover_window(21,80,200,scene,32);
    actions.dispatch(sinks);
    check(bridge.take(21,78,command) && command.action==PointerAction::hover);
    check(pointer_activity==0);
    bridge.click_window(21,80,200,scene,32,false);
    actions.dispatch(sinks);
    check(bridge.take(21,78,command) && command.action==PointerAction::activate);
    check(pointer_activity==1);

    bridge.hover_window(21,80,200,scene,32);
    bridge.click_window(21,40,100,scene,32,false);
    bridge.hover_window(21,50,300,scene,32);
    unsigned submitted=0;
    actions.drain([&](const at1_host_input::RoutedAction &action){
        check(action.target==at1_host_input::Target::pointer);
        const bool accepted=bridge.submit(action.pointer,21);
        check(accepted==(action.pointer.command.x!=80*65536/1921));
        submitted+=accepted;
    });
    check(submitted==2);
    check(bridge.take(21,78,command) && command.action==PointerAction::activate && command.x==40*65536/1921);
    check(bridge.take(21,78,command) && command.action==PointerAction::hover && command.x==50*65536/1921);
    check(command.gesture==bridge.hover_epoch());
    bridge.hover_window(21,60,100,scene,32);
    bridge.cancel_hover();
    check(command.gesture!=bridge.hover_epoch());
    actions.drain([&](const at1_host_input::RoutedAction &action){check(!bridge.submit(action.pointer,21));});
    check(!bridge.take(21,78,command));
    env.drawable_height=0;bridge.publish_environment(env);bridge.publish(surface);
    pending.clear();bridge.set_event_sink([&](const PointerDispatch &value){pending.push_back(value);});
    bridge.click_window(21,100,100,scene,32,false);check(pending.empty());
    // One displayed camera is captured with each event, including multiple
    // output frames between the same two EE publications.
    PointerBridge field;
    field.publish_environment({true,true,true,33,1920,1080,1920,1080});
    field.reset_scene_timeline(2);
    Surface ground{SurfaceKind::menu,91,20,false,true};ground.scene_pointer=ScenePointer::field;
    VisualCamera camera;camera.identity=(std::uint64_t(0x1400000)<<32)|7;
    camera.generation=1;camera.source_sample=9;camera.matrix[0]=1;camera.x_scale=.75f;
    field.shown_scene(2,20,camera);field.publish(ground);
    field.click(20,100,100,false);
    auto second=camera;second.matrix[12]=12.5f;
    field.shown_scene(2,20,second);
    check(field.take(20,91,command) && command.presented_frame==20 && command.visual_camera==camera);
    field.click(20,200,200,false);
    check(field.take(20,91,command) && command.visual_camera==second && command.x==200);
    field.shown_scene(2,21,second); // output reaches SDL before the EE surface
    field.click(21,300,300,false);check(!field.take(21,91,command));
    ground.frame=21;field.publish(ground);
    check(field.take(21,91,command) && command.frame==21 && command.presented_frame==21 && command.visual_camera==second);
    field.shown_scene(1,99,camera); // a previous restore cannot replace the receipt
    field.click(21,310,310,false);
    check(field.take(21,91,command) && command.presented_frame==21 && command.visual_camera==second);
    field.shown_scene(2,21,{}); // absent visual camera cannot use a 60 Hz matrix
    field.click(21,320,320,false);check(!field.take(21,91,command));
    field.click(30,320,320,true);
    check(field.take(30,91,command) && command.action==PointerAction::cancel);
    field.shown_scene(2,31,camera);ground.frame=31;field.publish(ground);
    field.click(31,330,330,false);
    check(!field.take(34,91,command)); // actual event age remains bounded
    ground.scene_pointer=ScenePointer::none;ground.frame=34;field.publish(ground);
    field.click(34,300,300,false);check(field.take(34,91,command));
    field.clear();field.reset_scene_timeline(3);
    ground.frame=20;ground.scene_pointer=ScenePointer::field;field.publish(ground);
    field.shown_scene(2,21,second);field.shown_scene(3,20,camera);
    field.click(20,400,400,false);
    check(field.take(20,91,command) && command.visual_camera==camera && command.x==400);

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
    battle.shown_scene(4,40,{});
    battle.publish(ring);
    battle.shown_scene(4,41,{}); // the visible frame reaches SDL before the EE surface
    battle.click(41,210,310,false);
    battle.wheel(41,280,360,1);
    check(!battle.take(41,92,command));
    ring.frame=41;battle.publish(ring);
    check(battle.take(42,92,command) && command.presented_frame==41 && command.action==PointerAction::activate);
    check(battle.take(42,92,command) && command.presented_frame==41 && command.action==PointerAction::increment);
    battle.shown_scene(4,41,camera); // another render of the same source-owned command UI
    battle.click(42,210,310,false);battle.wheel(42,280,360,1);
    check(battle.take(42,92,command) && command.action==PointerAction::activate && command.presented_frame==41);
    check(battle.take(42,92,command) && command.action==PointerAction::increment);
    Surface targets{SurfaceKind::menu,93,42,false,true,true};
    targets.scene_pointer=ScenePointer::battle_targets;
    battle.shown_scene(4,42,camera);battle.publish(targets);
    battle.wheel(42,280,360,1);
    check(battle.take(42,93,command) && command.action==PointerAction::increment);
    battle.click(42,210,310,true);
    check(battle.take(42,93,command) && command.action==PointerAction::cancel);
    battle.shown_scene(4,43,camera);
    battle.wheel(43,280,360,-8);
    check(!battle.take(43,93,command)); // target list still describes 42
    battle.click(43,210,310,false);check(!battle.take(43,93,command));
    targets.frame=43;battle.publish(targets);
    check(battle.take(43,93,command) && command.presented_frame==43 && command.action==PointerAction::decrement);
    check(battle.take(43,93,command) && command.presented_frame==43 && command.action==PointerAction::activate);

    // A pre-loss ACK may reach the EE after WSI retired the image. Settings
    // and battle have no geometry receipt to guard their short age fallback.
    for (auto scene : {ScenePointer::none,ScenePointer::battle_commands,ScenePointer::battle_targets}) {
        PointerBridge lost;
        HostEnvironment context{true,true,true,41,1920,1080,1920,1080};
        lost.publish_environment(context);
        lost.reset_scene_timeline(5);
        Surface page{SurfaceKind::menu,94,50,false,true,true};
        page.scene_pointer=scene;
        lost.shown_scene(5,50);
        lost.publish(page);
        lost.click(50,100,200,false);
        check(lost.take(50,94,command));
        lost.forget_scene();
        lost.publish(page);
        lost.click(50,100,200,false);
        check(!lost.take(50,94,command));
        ++context.viewport_revision;
        context.drawable_width=1600;
        lost.publish_environment(context);
        lost.shown_scene(4,51); // an old timeline cannot restore the window
        lost.publish(page);
        lost.wheel(51,100,200,1);
        check(!lost.take(51,94,command));
        lost.shown_scene(5,51);
        lost.click(51,100,200,false);
        check(!lost.take(51,94,command)); // no new owner publication yet
        page.frame=51;
        lost.publish(page);
        lost.click(51,100,200,false);
        check(lost.take(51,94,command) && command.presented_frame==51);
    }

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
        ui.shown_scene(7,100,{},a,3);ui.publish(menu_image,a);
        ui.click_window(100,px,py,fitted,45,false);
        check(ui.take(100,90,command) && command.presented_frame==100);
        check(command.x==std::int64_t(px)*65536/cw && command.y==std::int64_t(py)*65536/ch);
        ui.click_window(100,0,0,fitted,45,false);check(!ui.take(100,90,command)); // displayed bounds own admission
        auto obsolete=std::make_shared<PresentedGeometry>(*a);
        ++obsolete->identity.epoch;
        ui.shown_scene(7,100,{},obsolete);
        ui.click_window(104,px,py,fitted,45,false);
        check(!ui.take(104,90,command)); // playout does not authorize stale geometry
        ui.shown_scene(7,100,{},a,3);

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
        ui.shown_scene(7,100,{},unchanged);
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
            ui.shown_scene(7,101,{},changed);
            check(!ui.image_current(a) && !ui.image_fresh(112,100));
            ui.click_window(112,px,py,fitted,45,false);check(!ui.take(112,90,command));
        }
        ui.shown_scene(7,101,{},{});
        check(!ui.image_current(a));
        ui.shown_scene(7,101,{},a);
        ui.shown_scene(6,101,{},{}); // stale timeline cannot replace the selected color
        check(ui.image_current(a));
        ui.click_window(120,px,py,fitted,45,false);
        check(!ui.take(123,90,command)); // retained image does not extend the event lifetime

        ui.click_window(124,px,py,fitted,45,false);ui.forget_scene();
        check(!ui.image_current(a) && !ui.take(124,90,command));
        ui.publish(menu_image,a); // re-publishing source metadata cannot recover a lost GPU image
        ui.click_window(124,px,py,fitted,45,false);check(!ui.take(124,90,command));
        ui.shown_scene(7,100,{},a);ui.publish(menu_image,a);
        ui.click_window(124,px,py,fitted,45,false);check(ui.take(124,90,command));
        ++context.viewport_revision;context.drawable_width+=2;ui.publish_environment(context);
        check(!ui.image_current(a));
        ui.publish(menu_image,a);ui.click_window(125,px,py,fitted,46,false);
        check(!ui.take(125,90,command)); // a receipt from the preceding DPI/viewport is not reusable
    }

    std::printf("pointer spaces PASS: %u checks, source/canvas, DPI, epochs, drag, held UI and shown field camera\n",checks);
}
