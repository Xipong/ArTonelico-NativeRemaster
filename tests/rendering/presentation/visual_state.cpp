#include "at1_visual_state.hpp"
#include <cassert>
#include <cmath>
#include <iostream>
#include <numbers>

using namespace ps2;
using namespace scene_source;
constexpr Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
static Camera camera(std::int64_t ns,std::uint64_t sample=1,std::uint64_t generation=1) {
    Camera value;
    value.identity=7;value.generation=generation;value.sample=sample;
    value.time={1,ns};value.axes={identity[0],identity[1],identity[2]};
    value.eye={float(double(ns)*60/1e9),0,0,1};value.bias_zoom={0,0,1,0};
    value.view=scene_camera::view_from_pose(value.axes,value.eye,value.bias_zoom);
    value.projection=identity;
    return value;
}
static WorldDraw object(std::int64_t ns) {
    WorldDraw value;
    value.model=identity;value.model[3][0]=float(double(ns)*120/1e9);
    value.source.billboard={identity[0],identity[1],identity[2]};
    value.source.anchor={float(double(ns)*90/1e9),0,0,1};
    value.particle.translation={0,0,0,1};value.particle.camera_transform=identity;
    value.source.camera=camera(ns,std::uint64_t(ns+1));
    return value;
}
static void close(double got,double expected,double epsilon=0.00005) {assert(std::abs(got-expected)<epsilon);}

class AnalyticAnimation final :public WorldAnimation {
public:
    bool sample(std::int64_t time,unsigned joint,Matrix &model,Matrix &normal) const override {
        if(joint>=2)return false;
        model=identity;normal=identity;
        model[3][0]=float(double(time)*42/1e9+joint);
        return true;
    }
};

int main() {
    assert(source_time_ns(294912000,294912000)==1'000'000'000);
    assert(source_time_ns(294912000/60,294912000)==16'666'666);
    assert(source_time_ns(UINT64_MAX,294912000)==-1);
    assert(source_time_ns(1,0)==-1);

    // Independent output rates sample the same owner timeline. Neither a
    // draw ordinal nor a source-frame pair participates in this operation.
    for(unsigned rate:{60,73,90,117,144,165,170,240}) {
        visual_state::ObjectOwner owner;
        visual_state::CameraOwner view;
        WorldDraw current=object(0);
        std::int64_t source_tick=0;
        auto publish=[&] {
            const auto time=source_tick*1'000'000'000/60;
            current=object(time);
            current.visual=std::make_shared<const VisualWorldState>(VisualWorldState{
                {1,time},owner.publish(current,{1,time}),{},view.publish(current.source.camera)});
        };
        publish();
        for(unsigned output=1;output<=rate;++output) {
            const auto time=std::int64_t(output)*1'000'000'000/rate;
            while(source_tick*1'000'000'000/60<time) {++source_tick;publish();}
            const auto sampled=visual_state::evaluate(current,VisualTime{1,time});
            close(sampled.model[3][0],double(time)*120/1e9);
            close(sampled.source.anchor[0],double(time)*90/1e9);
            close(sampled.source.camera.eye[0],double(time)*60/1e9);
            close(sampled.source.camera.view[3][0],-double(time)*60/1e9);
        }
    }

    visual_state::ObjectOwner owner;
    auto a=object(0),b=object(16'666'666);
    owner.publish(a,{1,0});
    auto retained=std::make_shared<const VisualWorldState>(VisualWorldState{
        {1,16'666'666},owner.publish(b,{1,16'666'666}),{}, {}});
    b.visual=retained;
    const auto midpoint=visual_state::evaluate(b,8'333'333);
    close(midpoint.model[3][0],1);
    auto far=object(33'333'333);far.model[3][0]=1000;
    owner.publish(far,{2,33'333'333},true);
    close(visual_state::evaluate(b,8'333'333).model[3][0],1); // retained owner coefficients
    far.visual=std::make_shared<const VisualWorldState>(VisualWorldState{
        {2,33'333'333},owner.publish(far,{2,33'333'333}),{}, {}});
    close(visual_state::evaluate(far,1).model[3][0],1000); // seek/teleport cuts
    close(visual_state::evaluate(far,INT64_MAX).model[3][0],1000); // no extrapolation
    close(visual_state::evaluate(b,VisualTime{2,8'333'333}).model[3][0],b.model[3][0]);

    // Floor clipping and authored UV scroll belong to the geometry owner,
    // including the exact source anchors. Neither is frozen to output Hz.
    visual_state::ObjectOwner floor_owner;
    auto floor_from=object(0),floor_to=object(16'666'666);
    floor_from.floor_plane_count=floor_to.floor_plane_count=1;
    floor_from.floor_planes[0]={1,0,0,31.5f};
    floor_to.floor_planes[0]={1,0,0,-80.f};
    floor_from.uv_transform={1,2,3,4};floor_to.uv_transform={3,4,9,10};
    floor_owner.publish(floor_from,{1,0});
    floor_to.visual=std::make_shared<const VisualWorldState>(VisualWorldState{
        {1,16'666'666},floor_owner.publish(floor_to,{1,16'666'666}),{}, {}});
    const auto floor_mid=visual_state::evaluate(floor_to,8'333'333);
    close(floor_mid.floor_planes[0][3],-24.25);
    assert((floor_mid.uv_transform==Vector{2,3,6,7}));
    assert(visual_state::evaluate(floor_to,0).floor_planes==floor_from.floor_planes);
    assert(visual_state::evaluate(floor_to,16'666'666).floor_planes==floor_to.floor_planes);

    // A real rotation remains orthonormal, including a +/-pi wrap. The
    // expected angle is independent of the quaternion implementation.
    auto turn=[](double degrees) {
        Matrix m=identity;
        const auto angle=degrees*std::numbers::pi/180.;
        m[0][0]=m[1][1]=float(std::cos(angle));
        m[0][1]=float(std::sin(angle));m[1][0]=-m[0][1];
        return m;
    };
    visual_state::TransformKey left(turn(170)),right(turn(-170));
    const auto rotated=visual_state::transform(left,right,.5);
    close(rotated[0][0],-1);close(rotated[0][1],0);
    close(rotated[0][0]*rotated[0][0]+rotated[0][1]*rotated[0][1],1);

    // Parent placement is shared by every part. Different local matrices
    // and immutable resource selections do not receive separate phases.
    visual_state::ActorOwner actor;
    WorldActorPose from{{0,0,0,1},{identity[0],identity[1],identity[2]},0x80808080};
    auto to=from;to.anchor[0]=6;
    actor.publish(from,{1,0});
    auto placement=std::make_shared<const VisualWorldState>(VisualWorldState{
        {1,16'666'666},{},actor.publish(to,{1,16'666'666}),{}});
    for(unsigned part=0;part<7;++part) {
        auto value=object(16'666'666);value.model[3][0]=float(part);
        value.placement_visual=placement;
        const auto sampled=visual_state::evaluate(value,8'333'333);
        close(sampled.source.anchor[0],3);close(sampled.model[3][0],part);
    }

    // Authored skeletal sampling and weighted inverse-bind composition do
    // not quantize to the source publication or modify shared program state.
    auto animated=object(0);
    animated.animation=std::make_shared<AnalyticAnimation>();animated.animation_joint=1;
    auto program=std::make_shared<WorldModelState>();
    program->blend_animation[2]={animated.animation,0,identity};
    program->blend_animation[2].inverse_bind[3][0]=5;
    animated.program=program;
    const auto sampled=visual_state::evaluate(animated,123'456'789);
    close(sampled.model[3][0],123'456'789.*42/1e9+1);
    assert(sampled.visual_normal && sampled.visual_blend);
    close((*sampled.visual_blend)[2][3][0],123'456'789.*42/1e9+5);
    assert(!animated.visual_normal && !animated.visual_blend && program->blend[2][3][0]==0);
    animated.animation_joint=9;
    bool rejected=false;
    try {visual_state::evaluate(animated,0);}catch(const std::runtime_error &) {rejected=true;}
    assert(rejected);
    std::cout<<"visual owners: arbitrary output rates, camera/actor phases, cuts, leases and authored joints PASS\n";
}
