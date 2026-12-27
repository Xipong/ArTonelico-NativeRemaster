#include "render/source/world.cpp"
#include <cassert>
#include <cstdio>

using namespace ps2;
using namespace ps2::renderer;
using source::g_visual_owners;
using scene_source::VisualTime;

namespace {
WorldRetirements gpu_batch;
unsigned gpu_calls{};
}

namespace ps2::renderer::gpu {
void retire_world_geometry(const WorldRetirementLookup &lookup) {
    // GPU timed retirement must still observe the original acquired prefix.
    ++gpu_calls;
    gpu_batch=lookup.ordered();
}
}

int main() {
    auto &ring=queue::render();
    ring.start(64);
    constexpr std::uint64_t tag=std::uint64_t{1}<<63;
    constexpr std::int64_t tick=scene_source::nominal_tick_ns;
    const auto camera=field_camera::detached_visual_snapshot({});
    const auto actor=[&](unsigned addr,std::uint64_t frame,float x,bool battle=false) {
        scene_source::WorldDraw draw;
        draw.lifetime=1;draw.resource=tag|addr;draw.instance=200;
        scene_source::WorldActorPose pose;
        pose.anchor[0]=x;
        return g_visual_owners.actor(draw,camera,pose,frame,{7,std::int64_t(frame)*tick},11,battle);
    };
    actor(102,1,0);actor(104,1,0);
    const auto old=actor(102,2,8);
    const auto retained=actor(104,2,8);
    const auto sample=[](const auto &state,std::int64_t time) {
        scene_source::WorldPose pose;
        state->actor->sample(pose,time);
        return pose.anchor[0];
    };
    const auto mid=2*tick+tick/2;
    const auto past=sample(old,tick+tick/2);
    assert(past>3.9f && past<4.1f);

    // High-word identities are not guest addresses; only their low words
    // are used. Instance hits must not erase unrelated object/model rows.
    const auto publish=[&](unsigned instance,std::uint64_t resource) {
        scene_source::WorldDraw draw;
        draw.lifetime=1;draw.instance=instance;draw.resource=resource;
        draw.placement_visual=camera;
        g_visual_owners.publish(draw,{7,2*tick},11);
    };
    constexpr auto object_tag=std::uint64_t{1}<<48;
    publish(999,object_tag|102);
    publish(103,object_tag|104);
    publish(777,object_tag|UINT32_MAX);
    publish(999,tag|108);
    publish(109,tag|200);
    publish(777,tag|500);

    const auto post=[&](std::uint32_t begin,std::uint32_t bytes,VisualTime time) {
        ring.prepare_operand<VisualTime>()=time;
        ring.post({queue::kWorldRetire,begin,bytes});
    };
    const auto consume=[&](unsigned count) {
        queue::Header head;
        assert(ring.peek(head) && head.type==queue::kWorldRetire);
        assert(source::consume_world_retire()==count);
        for(unsigned i=0;i<count;++i)ring.pop();
    };
    constexpr WorldRetirements::Range ranges[]{
        {100,4,{7,60}}, {108,2,{8,50}}, {101,1,{7,40}},
        {104,0,{7,30}}, {UINT32_MAX-1,4,{7,20}}, {500,1,{}},
    };
    ring.hold();
    for(const auto &range:ranges)post(range.begin,range.bytes,range.retired);
    ring.post({queue::kSoftReset,0,0}); // any intervening marker must split the prefix
    post(104,1,{7,70});
    // The following, still unpublished work must not change the live maps.
    assert(ring.empty() && g_visual_owners.actors.size()==2);
    ring.flush();

    consume(std::size(ranges));
    assert(gpu_calls==1 && gpu_batch.ranges().size()==std::size(ranges));
    for(unsigned i=0;i<std::size(ranges);++i) {
        const auto &actual=gpu_batch.ranges()[i],&expected=ranges[i];
        assert(actual.begin==expected.begin && actual.bytes==expected.bytes && actual.retired==expected.retired);
    }
    assert(g_visual_owners.objects.size()==1 && g_visual_owners.objects.contains({1,103}));
    assert(g_visual_owners.models.size()==1 && g_visual_owners.models.contains({1,109}));
    assert(g_visual_owners.actors.size()==1 && !g_visual_owners.actors.contains({1,102}));
    assert(g_visual_owners.actors.at({1,104}).state==retained);

    // The surviving registration still interpolates, the reused guest
    // address must start cold, and an earlier sealed draw keeps its curve.
    const auto new_registration=actor(102,3,16);
    const auto continuing=actor(104,3,16);
    assert(sample(new_registration,mid)==16.f);
    assert(sample(continuing,mid)>11.9f && sample(continuing,mid)<12.1f);
    assert(sample(old,tick+tick/2)==past);

    queue::Header boundary;
    assert(ring.peek(boundary) && boundary.type==queue::kSoftReset);
    ring.pop();
    consume(1);
    assert(ring.empty() && gpu_calls==2 && gpu_batch.ranges().size()==1 && gpu_batch.ranges()[0].begin==104);
    assert(!g_visual_owners.actors.contains({1,104}) && g_visual_owners.actors.contains({1,102}));
    assert(g_visual_owners.objects.empty() && g_visual_owners.models.contains({1,109}));
    post(102,0,{7,80});
    consume(1);
    assert(ring.empty() && gpu_calls==3 && gpu_batch.ranges().size()==1 && !gpu_batch.ranges()[0].bytes);
    assert(g_visual_owners.actors.at({1,102}).state==new_registration);

    // Even a proven miss on the source side must still reach the GPU.
    const WorldRetirements disjoint{0x8000,1}, alias{0x02000000u+102,1};
    const auto &pages=g_visual_owners.retirement_pages;
    assert(!pages.may_touch(WorldRetirementLookup{disjoint}));
    post(0x8000,1,{7,81});
    consume(1);
    assert(gpu_calls==4 && gpu_batch.ranges().front().begin==0x8000);
    assert(pages.may_touch(WorldRetirementLookup{alias}));
    g_visual_owners.retire(WorldRetirementLookup{alias});
    assert(g_visual_owners.actors.at({1,102}).state==new_registration);

    // Replacing a resource under the same key retains conservative marks.
    // The old release must leave the new motion alive.
    publish(20,object_tag|0x10000);
    publish(20,object_tag|0x20000);
    publish(21,tag|0x30000);
    publish(21,tag|0x40000);
    const WorldRetirements prior{0x10000,1}, replacement{0x1ffff,2}, mesh{0x40000,1};
    const auto motion=g_visual_owners.objects.at({1,20}).state;
    g_visual_owners.retire(WorldRetirementLookup{prior});
    assert(g_visual_owners.objects.at({1,20}).state==motion);
    g_visual_owners.retire(WorldRetirementLookup{replacement});
    assert(!g_visual_owners.objects.contains({1,20}) && g_visual_owners.models.contains({1,21}));
    g_visual_owners.retire(WorldRetirementLookup{mesh});
    assert(!g_visual_owners.models.contains({1,21}));

    // Field and battle can share the low word but never a pose history.
    const auto field=actor(0x50000,4,0), battle=actor(0x50000,4,12,true);
    assert(field!=battle && sample(field,4*tick)==0 && sample(battle,4*tick)==12);
    assert(g_visual_owners.actors.size()==3);
    const WorldRetirements registration{0x50000,1};
    g_visual_owners.retire(WorldRetirementLookup{registration});
    assert(g_visual_owners.actors.size()==1 && g_visual_owners.actors.contains({1,102}));
    assert(sample(battle,4*tick)==12);
    g_visual_owners.current({7,5*tick},12);
    assert(!pages.may_touch(WorldRetirementLookup{registration}));
    publish(22,tag|0x60000);
    const WorldRetirements after_reset{0x60000,1};
    assert(pages.may_touch(WorldRetirementLookup{after_reset}));
    g_visual_owners.current({8,0},11);
    assert(!pages.may_touch(WorldRetirementLookup{after_reset}));
    // Clearing all source owners must not suppress a timed GPU release.
    post(0x60000,1,{8,91});
    consume(1);
    assert(gpu_calls==5 && gpu_batch.ranges().size()==1);
    assert(gpu_batch.ranges().front().retired.epoch==8 && gpu_batch.ranges().front().retired.time_ns==91);
    std::puts("PASS visual owner retirement");
}
