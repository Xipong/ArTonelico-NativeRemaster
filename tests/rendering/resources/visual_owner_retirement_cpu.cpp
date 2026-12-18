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
    const auto camera=std::make_shared<const scene_source::VisualWorldState>();
    const auto actor=[&](unsigned addr,std::uint64_t frame,float x) {
        scene_source::WorldDraw draw;
        draw.lifetime=1;draw.resource=tag|addr;draw.instance=200;
        scene_source::WorldActorPose pose;
        pose.anchor[0]=x;
        return g_visual_owners.actor(draw,camera,pose,frame,{7,std::int64_t(frame)*tick},11);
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
    g_visual_owners.objects[{1,999}].resource=tag|102;
    g_visual_owners.objects[{1,103}].resource=tag|104;
    g_visual_owners.objects[{1,777}].resource=tag|UINT32_MAX;
    g_visual_owners.models[{1,999}].resource=tag|108;
    g_visual_owners.models[{1,109}].resource=tag|200;
    g_visual_owners.models[{1,777}].resource=tag|500;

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
    std::puts("PASS visual owner retirement");
}
