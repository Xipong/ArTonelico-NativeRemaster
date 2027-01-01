// Exercise published renderer receipts and visible input outcomes. The actual
// Coordinator/source-author integration is covered by the desktop fixtures.
#include "desktop_pointer.hpp"
#include "at1_presented_geometry.hpp"
#include <cassert>
#include <cmath>
#include <chrono>
#include <future>
#include <latch>
#include <thread>
#include <cstdio>
#include <memory>

using namespace desktop_input;
namespace pg = at1::presented_geometry;

GeometryReceipt picture(std::uint64_t frame, std::uint64_t image,
                        std::uint32_t owner = 7, float scale = 1.f) {
    auto source = std::make_shared<pg::Source>();
    source->ticket = {{frame, 1, 1, frame + 100, owner}, 1};
    source->parts = 2;
    source->actions = std::make_shared<const unsigned>(42);
    source->actions_revision = frame;
    pg::add(*source, {100, 100, 220, 200});
    pg::Roster roster;
    roster.accept(frame, source->ticket.identity.serial, 1, 0);
    assert(!roster.complete(*source));
    roster.accept(frame, source->ticket.identity.serial, 1, 1);
    assert(roster.complete(*source));
    return pg::project(source, image, scale);
}
Surface menu(std::uint64_t generation, std::uint64_t frame) {
    Surface surface{};
    surface.kind = SurfaceKind::menu;
    surface.generation = generation;
    surface.frame = frame;
    surface.can_cancel = true;
    return surface;
}
void expect_click(PointerBridge &bridge, std::uint64_t tick,
                  std::uint64_t generation, std::uint64_t shown_frame,
                  const GeometryReceipt &image) {
    const int x = int((image->bounds[0].left + image->bounds[0].right) / 2);
    const int y = int((image->bounds[0].top + image->bounds[0].bottom) / 2);
    const auto result = bridge.click(tick, x, y, false);
    assert(result.owned && result.generation == generation && !result.buttons);
    PointerCommand command{};
    assert(bridge.take(tick, generation, command));
    assert(command.action == PointerAction::activate);
    assert(command.frame == tick && command.presented_frame == shown_frame);
    assert(command.x == x && command.y == y);
    assert(!bridge.take(tick, generation, command));
}
void verify_display_publication_during_retirement() {
    PointerBridge bridge;
    std::latch releasing(1),resume(1);
    // Keep an unobserved image exclusively in the presentation mailbox.
    GeometryReceipt old(new PresentedGeometry,[&](const PresentedGeometry *geometry) {
        releasing.count_down();
        resume.wait();
        delete geometry;
    });
    bridge.shown_scene(0,10,{},std::move(old));
    std::thread render([&] {bridge.shown_scene(0,11);});
    releasing.wait();
    auto input=std::async(std::launch::async,[&] {
        assert(bridge.displayed_source()==11);
        bridge.reset_scene_timeline(7);
        assert(!bridge.displayed_source());
    });
    const auto status=input.wait_for(std::chrono::seconds(3));
    resume.count_down();
    input.get();
    render.join();
    assert(status==std::future_status::ready);
    bridge.shown_scene(0,20);
    assert(!bridge.displayed_source());
    bridge.shown_scene(7,1);
    assert(bridge.displayed_source()==1);
}

void verify_coalesced_display_loss() {
    PointerBridge bridge;
    bridge.publish_environment({true,true,false,1,640,480,640,480});
    const auto image=picture(5,55);
    bridge.shown_scene(0,5,{},image);
    bridge.publish(menu(77,5),image);
    const int x=int(image->bounds[0].left+1),y=int(image->bounds[0].top+1);
    bridge.click(5,x,y,false);
    PointerDispatch delayed;
    bridge.set_event_sink([&](const PointerDispatch &event) {delayed=event;});
    bridge.click(5,x,y,false);
    assert(delayed.command.generation==77);
    // Both graphics notifications precede the next input read. Restoring
    // identical pixels cannot restore a queued or in-flight click.
    bridge.forget_scene();
    bridge.shown_scene(0,5,{},image);
    bridge.publish(menu(77,5),image);
    PointerCommand command;
    assert(!bridge.take(5,77,command));
    assert(!bridge.submit(delayed,5));
    bridge.set_event_sink({});
    expect_click(bridge,5,77,5,image);
}

void verify_source_environment_during_input_dispatch() {
    PointerBridge bridge;
    const HostEnvironment context{true,true,false,99,640,480,1280,960};
    bridge.publish_environment(context);
    bridge.publish(menu(77,10));
    std::latch dispatching(1),resume(1);
    bridge.set_event_sink([&](const PointerDispatch &) {
        dispatching.count_down();
        resume.wait();
    });
    std::thread host([&] {bridge.click(10,25000,25000,false);});
    dispatching.wait();
    auto ee=std::async(std::launch::async,[&] {return bridge.source_environment();});
    const auto status=ee.wait_for(std::chrono::seconds(3));
    resume.count_down();
    host.join();
    const auto snapshot=ee.get();
    assert(status==std::future_status::ready && snapshot.published && snapshot.focused &&
           !snapshot.widescreen && snapshot.viewport_revision==99 && snapshot.drawable_height==960);
}

void verify_action_replacement(float scale) {
    // The host may have routed the click already, or it may still be waiting
    // in the ordered dispatcher. Neither can apply to a different action map.
    for (bool deferred : {false,true}) for (unsigned change=0; change<3; ++change) {
        PointerBridge bridge;
        bridge.publish_environment({true,true,scale<1.f,1});
        const auto first=picture(11,111,7,scale);
        const auto x=int(first->bounds[0].left+20), y=int(first->bounds[0].top+20);
        bridge.shown_scene(0,11,{},first);
        bridge.publish(menu(99,11),first);
        PointerDispatch click;
        bridge.set_event_sink([&](const PointerDispatch &event) {click=event;});
        bridge.click(11,x,y,false);
        assert(click.command.frame==11);
        if (!deferred) assert(bridge.submit(click,11));
        auto next=std::make_shared<PresentedGeometry>(*first);
        ++next->identity.source;
        ++next->identity.serial;
        ++next->image;
        if (change==1) ++next->actions_revision;
        if (change==2) ++next->bounds[0].left;
        bridge.shown_scene(0,12,{},next);
        bridge.publish(menu(99,12),next);
        if (deferred) assert(bridge.submit(click,12)==(change==0));
        PointerCommand command{};
        assert(bridge.take(12,99,command)==(change==0));
        bridge.set_event_sink({});
        expect_click(bridge,12,99,12,next);
    }
}

int main() {
    verify_display_publication_during_retirement();
    verify_coalesced_display_loss();
    verify_source_environment_during_input_dispatch();
    for (float scale : {1.f, .8333333f, .75f, .5714286f}) {
        verify_action_replacement(scale);
        PointerBridge bridge;
        HostEnvironment environment{};
        environment.published = environment.focused = true;
        environment.viewport_revision = 1;
        bridge.publish_environment(environment);
        const auto displayed = picture(11, 111, 7, scale);
        assert(displayed);
        bridge.shown_scene(0, 11,{}, displayed);
        bridge.publish(menu(99, 11), displayed);
        expect_click(bridge, 12, 99, 11, displayed);

        // Preparing/discarding later frames does not change the visible author.
        // No failed present is published by the renderer boundary.
        for (unsigned frame = 12; frame < 30; ++frame) {
            const auto discarded = picture(frame, 100 + frame, 7, scale);
            assert(discarded);
            expect_click(bridge, frame, 99, 11, displayed);
        }
        // Input-event age stays bounded even when pixels are retained longer.
        bridge.click(30, int(displayed->bounds[0].left + 1),
                     int(displayed->bounds[0].top + 1), false);
        PointerCommand command{};
        assert(!bridge.take(33, 99, command));

        // A successful image without complete geometry must not reuse old hits.
        bridge.shown_scene(0, 30,{}, {});
        assert(!bridge.image_current(displayed));
        assert(!bridge.click(30, 20000, 20000, false).generation);
        assert(!bridge.take(30, 99, command));
        bridge.shown_scene(0, 30,{}, displayed);
        expect_click(bridge, 30, 99, 11, displayed);

        // Unchanged UI can remain clickable on an interpolated world image.
        auto same_ui = std::make_shared<PresentedGeometry>(*displayed);
        same_ui->image = 999;
        bridge.shown_scene(0, 30,{}, same_ui);
        assert(bridge.image_current(displayed));
        expect_click(bridge, 30, 99, 11, displayed);
        for (unsigned fault = 0; fault < 6; ++fault) {
            auto foreign = std::make_shared<PresentedGeometry>(*same_ui);
            if (fault == 0) ++foreign->identity.owner;
            if (fault == 1) ++foreign->identity.epoch;
            if (fault == 2) ++foreign->identity.viewport;
            if (fault == 3) ++foreign->actions_revision;
            if (fault == 4) ++foreign->bounds[0].left;
            if (fault == 5) foreign->count = 0;
            bridge.shown_scene(0, 30,{}, foreign);
            assert(!bridge.image_current(displayed));
            bridge.click(30, 20000, 20000, false);
            assert(!bridge.take(30, 99, command));
        }
        bridge.shown_scene(0, 30,{}, displayed);
        // Outside the actual drawn region is never a valid menu action.
        bridge.click(30, 0, 0, false);
        assert(!bridge.take(30, 99, command));
        expect_click(bridge, 30, 99, 11, displayed);

        const auto next = picture(31, 131, 8, scale);
        bridge.click(30, int(displayed->bounds[0].left + 1),
                     int(displayed->bounds[0].top + 1), false);
        bridge.shown_scene(0, 31,{}, next);
        bridge.publish(menu(100, 31), next);
        assert(!bridge.take(31, 100, command)); // previous modal's click was retired
        expect_click(bridge, 31, 100, 31, next);
        environment.focused = false;
        bridge.publish_environment(environment);
        environment.focused = true;
        bridge.publish_environment(environment);
        assert(!bridge.click(31, 20000, 20000, false).generation);
        bridge.publish(menu(100, 31), next);
        expect_click(bridge, 31, 100, 31, next);
        ++environment.viewport_revision;
        bridge.publish_environment(environment);
        bridge.publish(menu(100, 31), next);
        assert(!bridge.click(31, 20000, 20000, false).generation);
        bridge.clear();
        assert(!bridge.click(31, 20000, 20000, false).owned);
    }
    std::puts("pointer presentation retirement PASS: retained/partial/foreign images, action age and modal/focus/viewport retirement");
}
