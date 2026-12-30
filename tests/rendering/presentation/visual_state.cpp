#include "at1_visual_state.hpp"
#include "at1_room_visibility.hpp"
#include "visual_clock.hpp"
#include <cassert>
#include <cmath>
#include <iostream>
#include <latch>
#include <limits>
#include <thread>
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
    value.billboard={identity[0],identity[1],identity[2]};
    value.anchor={float(double(ns)*90/1e9),0,0,1};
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

// A source can cut a trajectory and then refine the same event, without
// advancing its clock. A later write changes the endpoint, not the preceding
// interval. Existing consumers must still see their original sealed endpoint.
static void coalesced_discontinuities() {
    constexpr std::int64_t tick=16'666'666;
    constexpr VisualTime start{1,0},event{1,tick},next{1,2*tick};
    constexpr auto middle=tick/2,after=tick+tick/2;
    {
        visual_state::CameraOwner owner;
        auto at=[&](VisualTime time,float x,std::uint64_t sample) {
            auto value=camera(time.time_ns,sample);
            value.time=time;value.eye[0]=x;
            value.view=scene_camera::view_from_pose(value.axes,value.eye,value.bias_zoom);
            return value;
        };
        owner.publish(at(start,0,1));
        const auto sealed=owner.publish(at(event,100,2),true);
        owner.publish(at(event,100,2)); // exact duplicate
        owner.publish(at(event,120,3));
        close(owner.current()->sample(middle).eye[0],0);
        close(owner.current()->sample(tick-1).eye[0],0);
        close(owner.current()->sample(tick).eye[0],120);
        close(sealed->sample(middle).eye[0],0);
        close(sealed->sample(tick).eye[0],100);
        owner.publish(at(next,140,4));
        close(owner.current()->sample(after).eye[0],130);
        close(owner.current()->sample(tick).eye[0],120);
    }
    for(bool forward:{false,true}) {
        visual_state::CameraOwner owner;
        owner.publish(camera(0,1));
        if(forward) {
            const auto sealed=owner.seal(middle);
            owner.publish(camera(tick,2));
            const auto arrival=sealed.curve->forward();
            assert(arrival);
            close(arrival->sample(middle).eye[0],.5);
        } else {
            owner.publish(camera(tick,2));
            close(owner.seal(tick).curve->sample(middle).eye[0],.5);
        }
        auto edit=camera(tick,3);
        edit.eye[0]=.25f;
        edit.view=scene_camera::view_from_pose(edit.axes,edit.eye,edit.bias_zoom);
        owner.publish(edit);
        // The following output samples farther along the issued trajectory.
        // The revision is visible at its exact EE timestamp.
        close(owner.current()->sample(tick*3/4).eye[0],.75);
        assert(owner.current()->sample(tick).view==edit.view);
        owner.publish(camera(2*tick,4));
        close(owner.current()->sample(after).eye[0],1.125);
    }
    for(unsigned fields:{visual_state::ObjectCurve::all,visual_state::ObjectCurve::model,
                         visual_state::ObjectCurve::fog}) {
        visual_state::ObjectOwner owner;
        auto at=[&](VisualTime time,float x) {
            auto value=object(time.time_ns);
            value.model[3][0]=x;value.anchor[0]=x;value.fog=x;
            return value;
        };
        owner.publish(at(start,0),start,false,1,fields);
        const auto sealed=owner.publish(at(event,100),event,true,2,fields);
        owner.publish(at(event,100),event,false,2,fields);
        const auto edited=owner.publish(at(event,120),event,false,2,fields);
        const auto check=[&](const auto &curve,std::int64_t time,float x) {
            auto draw=object(time);curve->sample(draw,time);
            if(fields&visual_state::ObjectCurve::model)close(draw.model[3][0],x);
            if(fields&visual_state::ObjectCurve::placement)close(draw.anchor[0],x);
            if(fields&visual_state::ObjectCurve::fog)close(draw.fog,x);
        };
        check(edited,middle,0);check(edited,tick-1,0);check(edited,tick,120);
        check(sealed,middle,0);check(sealed,tick,100);
        const auto continuous=owner.publish(at(next,140),next,false,3,fields);
        check(continuous,after,130);check(continuous,tick,120);
        owner.reset();
        const auto restarted=owner.publish(at(start,20),start,false,1,fields);
        check(restarted,0,20);
    }
    {
        visual_state::ActorOwner owner;
        WorldActorPose pose{{0,0,0,1},{identity[0],identity[1],identity[2]},0x80808080};
        owner.publish(pose,start);
        pose.anchor[0]=100;
        const auto sealed=owner.publish(pose,event,true);
        owner.publish(pose,event);
        pose.anchor[0]=120;
        const auto edited=owner.publish(pose,event);
        const auto check=[&](const auto &curve,std::int64_t time,float x) {
            auto draw=object(time);curve->sample(draw,time);
            close(draw.anchor[0],x);
        };
        check(edited,middle,0);check(edited,tick-1,0);check(edited,tick,120);
        check(sealed,middle,0);check(sealed,tick,100);
        pose.anchor[0]=140;
        const auto continuous=owner.publish(pose,next);
        check(continuous,after,130);check(continuous,tick,120);
    }
}

// Two edits at the same instant can choose different geometry. The already
// sealed UV intervals stay readable after both source meshes are retired.
static void retained_uv_decisions() {
    visual_state::ObjectOwner owner;
    auto draw=object(0);
    draw.geometry=std::make_shared<WorldGeometry>();
    std::weak_ptr<const WorldGeometry> first=draw.geometry;
    draw.uv_transform[2]=10;
    owner.publish(draw,{1,0});
    owner.observe({1,10});
    draw.uv_transform[2]=20;
    const auto scroll=owner.publish(draw,{1,10});
    draw.geometry=std::make_shared<WorldGeometry>();
    std::weak_ptr<const WorldGeometry> second=draw.geometry;
    draw.uv_transform[2]=30;
    const auto switch_mesh=owner.publish(draw,{1,10});
    owner.reset();
    assert(first.expired() && !second.expired());
    draw.geometry.reset();
    assert(second.expired());
    scroll->sample(draw,5);close(draw.uv_transform[2],15);
    switch_mesh->sample(draw,9);close(draw.uv_transform[2],10);
    switch_mesh->sample(draw,10);close(draw.uv_transform[2],30);
}

// A captured camera without a live channel must obey the same epoch check
// for standalone effect projection and for a retained scene observation.
static void detached_camera_epochs() {
    const auto first=camera(0,1),last=camera(16'000'000,2);
    const auto curve=std::make_shared<const visual_state::CameraCurve>(first,last,false);
    const VisualWorldState valid{last.time,{},{},curve};
    const VisualWorldState stale{{2,last.time.time_ns},{},{},curve};
    const auto verify=[&] {
        Camera value=first;
        assert(!visual_state::evaluate_camera(value,stale,8'000'000) && value==first);
        assert(visual_state::evaluate_camera(value,valid,8'000'000));
        const auto expected=curve->sample(8'000'000);
        assert(value==expected);
        assert(!visual_state::evaluate_camera(value,stale,8'000'000) && value==expected);
    };
    verify();
    visual_state::SceneSampleScope scope;
    verify();
}

// A paused source reader may hold the sampled camera while a visual output
// samples the very same publications at a different time.
static void independent_scene_readers() {
    constexpr std::int64_t tick=16'000'000,early=tick/4,late=tick*3/4;
    const auto camera_curve=std::make_shared<const visual_state::CameraCurve>(
        camera(0,1),camera(tick,2),false);
    visual_state::ActorOwner actor;
    WorldActorPose pose{{0,0,0,1},{identity[0],identity[1],identity[2]},0x80808080};
    actor.publish(pose,{1,0});
    pose.anchor[0]=8;
    pose.rgba=0x80404040;
    const auto actor_curve=actor.publish(pose,{1,tick});
    auto retained=object(0);
    retained.visual=std::make_shared<const VisualWorldState>(VisualWorldState{
        {1,tick},{},actor_curve,camera_curve});
    std::latch paused{1},sampled{1};
    std::thread source([&] {
        visual_state::SceneSampleScope scope;
        const auto &held=camera_curve->sample(early);
        const auto expected=held;
        auto first=visual_state::evaluate(retained,early);
        paused.count_down();
        sampled.wait();
        assert(held==expected && first.camera==expected);
        const auto next=visual_state::evaluate(retained,early);
        assert(next.camera==expected);
        close(next.anchor[0],2);
        assert(next.tint==first.tint);
    });
    paused.wait();
    {
        visual_state::SceneSampleScope scope;
        for(const auto opacity:{32u,96u,112u}) {
            auto part=retained;
            part.actor_opacity=static_cast<std::uint8_t>(opacity);
            const auto visual=visual_state::evaluate(part,late);
            assert(visual.camera==camera_curve->sample(late));
            close(visual.camera.eye[0],.72);
            close(visual.anchor[0],6);
            assert(visual.tint>>24==opacity);
        }
    }
    sampled.count_down();
    source.join();
}

static void authored_camera_reads() {
    constexpr auto time=16'000'000;
    visual_state::CameraOwner owner;
    owner.publish(camera(0,1));
    auto draw=object(time);
    draw.source.camera=camera(time,2);
    const auto captured=owner.publish(draw.source.camera);
    const visual_state::CameraBinding binding{owner.updates(),captured};
    draw.visual=std::make_shared<const VisualWorldState>(VisualWorldState{
        {1,time},{},{},captured,binding.channel});
    auto edit=draw.source.camera;
    edit.sample=3;
    edit.view[3][0]-=4;
    edit.eye[0]+=4;
    owner.publish(edit);
    const auto check=[&](auto &expected) {
        const auto evaluated=visual_state::evaluate(draw,time);
        assert(evaluated.camera==expected);
    };
    for(auto recording:{std::span<const visual_state::CameraBinding>{&binding,1},
                        std::span<const visual_state::CameraBinding>{}}) {
        visual_state::SceneSampleScope output(nullptr,false,{},recording,time);
        check(edit);
        {
            visual_state::SceneSampleScope physical(nullptr,false,{},recording,time,visual_state::SceneHistory::authored);
            check(draw.source.camera);
        }
        check(edit);
    }

    // A draw whose owner is missing from both tables still has a camera
    // lease that covers its time after the producer compacts live history.
    for(unsigned i=2;i<=10;++i)owner.publish(camera(std::int64_t(i)*time,i+2));
    visual_state::SceneSampleScope delayed(nullptr,false,{}, {},time);
    check(draw.source.camera);
}

static void membership_during_retirement() {
    auto life=std::make_shared<visual_state::WorldLifetime>(1,10);
    const auto same_life=life;
    auto fixed=std::make_shared<visual_state::WorldLifetime>(1,10,INT64_MAX,true);
    visual_state::SceneSampler sampler;
    {
        visual_state::SceneSampleScope frame(&sampler);
        assert(!visual_state::world_visible(life,9));
        assert(visual_state::world_visible(life,20));
        assert(visual_state::world_visible(fixed,9));
        std::thread author([&] {life->retire(20,true);fixed->retire(20,true);});
        author.join();
        assert(visual_state::world_visible(same_life,20));
        assert(visual_state::world_visible(fixed,9));
        visual_state::SceneSampleScope physical(nullptr,false);
        assert(!visual_state::world_visible(same_life,20));
        assert(!visual_state::world_visible(fixed,9));
    }
    {
        visual_state::SceneSampleScope next(&sampler);
        assert(visual_state::world_visible(same_life,19));
        assert(!visual_state::world_visible(same_life,20));
        assert(visual_state::world_visible(fixed,10));
        assert(!visual_state::world_visible(fixed,9));
    }
}

static void sampled_pose_ownership() {
    std::weak_ptr<const WorldGeometry> geometry;
    std::weak_ptr<const WorldModelState> program;
    std::weak_ptr<const VisualWorldState> motion;
    WorldSample sampled;
    WorldPose exact;
    Camera view;
    {
        auto source=object(0);
        source.anchor[1]=-0.f;
        source.geometry=std::make_shared<const WorldGeometry>();geometry=source.geometry;
        source.program=std::make_shared<const WorldModelState>();program=source.program;
        visual_state::ObjectOwner owner;
        source.visual=std::make_shared<const VisualWorldState>(VisualWorldState{
            {1,0},owner.publish(source,{1,0}),{},{}});
        motion=source.visual;exact=source;view=source.source.camera;
        sampled=visual_state::evaluate(source,0);
    }
    // The observation survives retirement of its source while retaining no
    // mesh, material program or animation channel. Signed source endpoints
    // remain bit-exact in the same canonical pose used by GPU reuse checks.
    assert(geometry.expired() && program.expired() && motion.expired());
    assert(std::memcmp(&exact,static_cast<const WorldPose *>(&sampled),sizeof exact)==0);
    assert(sampled.camera==view);
}

static void shared_world_observation() {
    const auto state=[](float offset) {
        auto a=identity,b=identity;
        a[3][0]=offset;
        b[3][0]=offset+25.f;
        auto segment=std::make_shared<visual_state::ModelSegment>(VisualTime{1,0},a,VisualTime{1,100},b,false);
        return std::make_shared<const VisualWorldState>(VisualWorldState{
            {1,100},std::make_shared<const visual_state::ObjectCurve>(segment,nullptr),{},{}});
    };
    auto channel=std::make_shared<VisualWorldChannel>();
    auto source=object(0);
    source.visual=state(2);
    source.visual_updates=channel;
    channel->publish(source.visual);
    visual_state::SceneSampler sampler;
    const auto read=[&](std::int64_t time=40) {
        return visual_state::evaluate(source,{1,time}).model[3][0];
    };
    {
        visual_state::SceneSampleScope output(&sampler);
        close(read(),12);
        channel->publish(state(10));
        {
            visual_state::SceneSampleScope recording;
            close(read(),12);
        }
        close(read(80),22);
    }
    {
        // A new output observes the same-time edit. Nested physical
        // materialization still uses the original captured author.
        visual_state::SceneSampleScope output(&sampler);
        close(read(),20);
        {
            visual_state::SceneSampleScope source_read(nullptr,false,{}, {},40,visual_state::SceneHistory::authored);
            close(read(),12);
        }
        close(read(80),30);
    }
    close(read(),20);
    channel->publish(state(30));
    close(read(),40);
}

// A pan, zoom or particle resize must not spuriously rotate a held
// direction. Even a one-bit change can move a corner onto another 12.4 cell.
static void held_orientations() {
    for(int degrees=-180;degrees<=180;++degrees) {
        const auto angle=degrees*std::numbers::pi/180.;
        const float c=float(std::cos(angle)),s=float(std::sin(angle));
        auto a=camera(0,1);
        a.axes={Vector{c,0,-s,0},Vector{0,1,0,0},Vector{s,0,c,0}};
        a.eye={15,2,-30,1};
        a.view=scene_camera::view_from_pose(a.axes,a.eye,a.bias_zoom);
        auto b=a;
        b.sample=2;b.time.time_ns=100;
        b.projection[0][0]=b.projection[1][1]=b.bias_zoom[2]=2;
        visual_state::CameraOwner owner;
        owner.publish(a);
        const auto zoom=owner.publish(b)->sample(50);
        assert(zoom.axes==a.axes && zoom.view==a.view && zoom.projection[0][0]==1.5f);
        auto pan=b;
        pan.sample=3;pan.time.time_ns=200;
        pan.eye[1]=6;
        pan.view=scene_camera::view_from_pose(pan.axes,pan.eye,pan.bias_zoom);
        const auto moved=owner.publish(pan)->sample(150);
        auto expected=a.view;expected[3][1]=-4;
        assert(moved.axes==a.axes && moved.view==expected && moved.eye[1]==4);

        auto first=object(0),last=object(100);
        first.particle.extent_rotation={-10,15,c,s};
        last.particle.extent_rotation={-20,25,c,s};
        visual_state::ObjectOwner particles;
        particles.publish(first,{1,0});
        WorldPose pose;
        particles.publish(last,{1,100})->sample(pose,50);
        assert((pose.particle.extent_rotation==Vector{-15,20,c,s}));
    }
}

static void fractional_pose_equivalence() {
    using namespace ps2::visual_state;
    constexpr auto big=std::numeric_limits<float>::max();
    constexpr auto nan=std::numeric_limits<float>::quiet_NaN();
    constexpr auto small=std::numeric_limits<float>::denorm_min();
    const Vector right{big,2,-0.f,-small};
    for(auto left:{Vector{-big,-1,0,small},Vector{big,nan,-0.f,small},
                   Vector{1,2,-0.f,-2*small},Vector{big,2,0.f,-small}}) {
        for(float t:{0.f,.001f,.25f,.5f,.99f,1.f}) {
            auto expected=left;
            if(t!=0 && left!=right) {
                for(unsigned i=0;i<4;++i)
                    expected[i]=t==1 ? right[i] : std::lerp(left[i],right[i],t);
            }
            const auto actual=mix(left,right,t);
            assert(!std::memcmp(&actual,&expected,sizeof actual));
        }
    }

    // The compact translation and emitter paths share the same half-open
    // phase as general motion. A direct float ratio hits 1 one ns too soon.
    {
        constexpr VisualTime start{1,0},end{1,40'000'000};
        auto moved=identity;
        moved[3][0]=1.f;
        const auto model=model_segment(start,identity,end,moved,false);
        auto first=object(0),last=first;
        last.anchor[0]=1.f;
        const ParticleSegment particle(start,first,end,last,false);
        WorldPose pose;
        for(auto time : {end.time_ns-1,end.time_ns}) {
            particle.sample(pose,time);
            model->sample(pose,time);
            assert(pose.anchor[0]==pose.model[3][0]);
            if(time<end.time_ns)assert(pose.anchor[0]>.99f && pose.anchor[0]<1.f);
            else assert(pose.anchor[0]==1.f);
        }
    }

    constexpr VisualTime start{1,10},end{1,110};
    auto a=object(0),b=a;
    a.model[3]={-7,-0.f,1,1};b.model[3]={4,0.f,-3,1};
    for(bool cut:{false,true}) {
        const ModelSegment general(start,a.model,end,b.model,cut);
        const auto compact=model_segment(start,a.model,end,b.model,cut);
        for(int time:{0,10,11,45,109,110,111}) {
            WorldPose expected,actual;
            general.sample(expected,time);compact->sample(actual,time);
            assert(!std::memcmp(&actual,&expected,sizeof actual));
        }
    }

    b.model=a.model;
    b.model[1][0]=-0.f;
    b.anchor={-7,1,5,1};
    b.particle.translation={2,1,-1,1};
    b.particle.extent_rotation={6,4,0,1};
    b.floor_planes[3][2]=-17;
    b.uv_transform[3]=-0.f;
    constexpr auto fields=ObjectCurve::all&~ObjectCurve::fog;
    for(bool cut:{false,true}) {
        const ObjectChannels general(start,a,end,b,cut,fields,false);
        ObjectOwner emitter;
        emitter.publish(a,start,false,1,fields);
        const auto compact=emitter.publish(b,end,cut,2,fields);
        for(int time:{11,51,109,110,111}) {
            WorldPose expected,actual;
            actual.fog=expected.fog=37.f;
            general.sample(expected,time);compact->sample(actual,time);
            assert(!std::memcmp(&actual,&expected,sizeof actual));
        }
    }
}

static void mesh_observations() {
    using namespace ps2::visual_state;
    struct Animation final : WorldAnimation {
        struct Source final : Reader {
            unsigned &reads;
            explicit Source(unsigned &count):reads(count) {}
            bool sample(std::int64_t time,unsigned joint,Matrix &m,Matrix &n) override {
                ++reads;m=n=identity;m[3][0]=float(time);n[0][0]=float(joint);
                return true;
            }
        };
        mutable unsigned reads{};
        std::unique_ptr<Reader> make_reader() const override {return std::make_unique<Source>(reads);}
        bool sample(std::int64_t,unsigned,Matrix &,Matrix &) const override {return false;}
    };
    auto draw=object(0);
    auto animation=std::make_shared<Animation>();
    draw.animation=animation;
    ObjectOwner owner;
    draw.fog=5;owner.publish(draw,{1,0},false,1,ObjectCurve::fog);
    draw.fog=15;owner.publish(draw,{1,10},false,2,ObjectCurve::fog);
    draw.fog=100;draw.model[3][0]=90;
    const auto curve=owner.publish(draw,{1,20},false,3,ObjectCurve::model);
    draw.visual=std::make_shared<const VisualWorldState>(VisualWorldState{{1,20},curve,{},{}});
    SceneSampler sampler;
    for(unsigned frame=0;frame<2;++frame) {
        SceneSampleScope scope(&sampler);
        draw.animation_joint=7;
        for(int mesh=0;mesh<3;++mesh) {
            const auto value=evaluate(draw,5);
            assert(value.model[3][0]==5 && value.normal->at(0)[0]==7 && value.fog==10);
        }
        assert(animation->reads==frame*4+1);
        assert(evaluate(draw,10).fog==15); // exact boundary belongs to the fog leaf
        assert(evaluate(draw,15).model[3][0]==15);
        draw.animation_joint=8;
        assert(evaluate(draw,15).normal->at(0)[0]==8);
        auto other=draw;
        const auto replacement=std::make_shared<Animation>();
        other.animation=replacement;
        assert(evaluate(other,15).model[3][0]==15 && replacement->reads==1);
        assert(animation->reads==frame*4+4);
    }
}

int main() {
    {
        visual_state::CameraFrame frame;
        frame.count=frame.capacity;
        assert(frame.view().size()==frame.capacity);
        ++frame.count;
        try {
            (void)frame.view();
            assert(false);
        } catch(const std::length_error &) {}
    }
    fractional_pose_equivalence();
    mesh_observations();
    held_orientations();
    shared_world_observation();
    sampled_pose_ownership();
    authored_camera_reads();
    detached_camera_epochs();
    independent_scene_readers();
    membership_during_retirement();
    coalesced_discontinuities();
    retained_uv_decisions();
    // A native camera update reaches a retained resource without another
    // raster publication. The sampled lease is immutable and epoch scoped.
    visual_state::CameraOwner moving_camera;
    auto retained_view=object(0);
    moving_camera.publish(retained_view.source.camera);
    retained_view.visual=std::make_shared<const VisualWorldState>(VisualWorldState{
        {1,0},{},{},moving_camera.current(),moving_camera.updates()});
    retained_view.placement_visual=std::make_shared<const VisualWorldState>(VisualWorldState{
        {1,0},{},{},moving_camera.current()});
    moving_camera.publish(camera(16'666'666,2));
    close(visual_state::evaluate(retained_view,8'333'333).camera.eye[0],.5);
    close(retained_view.visual->camera->sample(8'333'333).eye[0],0);
    for(unsigned tick=2;tick<10;++tick)moving_camera.publish(camera(std::int64_t(tick)*16'666'666,tick+1));
    close(visual_state::evaluate(retained_view,8'333'333).camera.eye[0],0); // producer ran ahead
    auto reset_camera=camera(33'333'333,3);reset_camera.time.epoch=2;
    moving_camera.publish(reset_camera,true);
    close(visual_state::evaluate(retained_view,8'333'333).camera.eye[0],0);

    // Retained draws share a camera owner. Publishing while an image is
    // recorded cannot change its camera halfway through the action stream.
    // Compaction between images must not restore the resource's birth pose.
    {
        visual_state::CameraOwner moving;
        visual_state::SceneSampler sampler;
        auto draw=object(0);
        moving.publish(draw.source.camera);
        draw.visual=std::make_shared<const VisualWorldState>(VisualWorldState{
            {1,0},{},{},moving.current(),moving.updates()});
        moving.publish(camera(16'666'666,2));
        visual_state::CameraFrame sealed;
        sealed.bindings[sealed.count++]=moving.seal(16'666'666);
        {
            visual_state::SceneSampleScope scope(&sampler,true,sealed.view());
            close(visual_state::evaluate(draw,8'333'333).camera.eye[0],.5);
            auto edit=camera(16'666'666,3);
            edit.eye[0]=2;
            edit.view=scene_camera::view_from_pose(edit.axes,edit.eye,edit.bias_zoom);
            moving.publish(edit);
            auto second_draw=draw;
            second_draw.visual=std::make_shared<const VisualWorldState>(VisualWorldState{
                {1,16'666'666},{},{},moving.current(),moving.updates()});
            close(visual_state::evaluate(second_draw,8'333'333).camera.eye[0],.5);
        }
        for(unsigned tick=2;tick<10;++tick)
            moving.publish(camera(std::int64_t(tick)*16'666'666,tick+2));
        auto later_draw=draw;
        later_draw.visual=std::make_shared<const VisualWorldState>(VisualWorldState{
            {1,149'999'994},{},{},moving.current(),moving.updates()});
        // No earlier rendered output is needed to preserve the interval.
        // The queued source owns it, even when the first draw has only its
        // birth pose and the other draw has a newer, non-covering history.
        for(bool reverse:{false,true}) {
            visual_state::SceneSampler fresh;
            visual_state::SceneSampleScope scope(&fresh,true,sealed.view());
            const auto &first=reverse ? later_draw : draw;
            const auto &second=reverse ? draw : later_draw;
            close(visual_state::evaluate(first,12'500'000).camera.eye[0],.75);
            close(visual_state::evaluate(second,12'500'000).camera.eye[0],.75);
        }
        sealed.bindings[0]=moving.seal(149'999'994);
        {
            visual_state::SceneSampleScope scope(&sampler,true,sealed.view());
            close(visual_state::evaluate(draw,145'833'327).camera.eye[0],8.75);
        }
        sampler.reset();
        auto cut=camera(0,1,2);
        cut.time.epoch=2;
        moving.publish(cut,true);
        assert(moving.updates()!=sealed.bindings[0].channel);
        draw.visual=std::make_shared<const VisualWorldState>(VisualWorldState{
            {2,0},{},{},moving.current(),moving.updates()});
        {
            visual_state::SceneSampleScope scope(&sampler);
            close(visual_state::evaluate(draw,0).camera.eye[0],0);
        }
    }

    // A source seal can fall between camera keys. Its closing coefficient
    // remains available even after the producer compacts the live history.
    {
        visual_state::CameraOwner moving;
        auto draw=object(0);
        moving.publish(draw.source.camera);
        draw.visual=std::make_shared<const VisualWorldState>(VisualWorldState{
            {1,0},{},{},moving.current(),moving.updates()});
        moving.publish(camera(16'666'666,2));
        visual_state::CameraFrame sealed;
        sealed.bindings[sealed.count++]=moving.seal(20'000'000);
        // Same-time publication after the seal must not rewrite its endpoint.
        auto edit=camera(16'666'666,3);
        edit.eye[0]=2;
        edit.view=scene_camera::view_from_pose(edit.axes,edit.eye,edit.bias_zoom);
        moving.publish(edit);
        for(unsigned tick=2;tick<10;++tick)
            moving.publish(camera(std::int64_t(tick)*16'666'666,tick+3));
        visual_state::SceneSampler sampler;
        visual_state::SceneSampleScope scope(&sampler,true,sealed.view(),{},20'000'000);
        close(visual_state::evaluate(draw,20'000'000).camera.eye[0],1.2);
    }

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
            close(sampled.anchor[0],double(time)*90/1e9);
            close(sampled.camera.eye[0],double(time)*60/1e9);
            close(sampled.camera.view[3][0],-double(time)*60/1e9);
        }
    }

    // The real EE publisher queues before waiting for its natural paced edge.
    // Display timestamps can therefore lie before the newest segment begins.
    // One-tick delay still means constant velocity, including noninteger rates.
    for(unsigned rate:{70,170}) {
        constexpr std::int64_t second=1'000'000'000,origin=10*second,game_origin=second;
        constexpr std::int64_t period=second/60,early=10'000'000;
        host_presentation::VisualClock clock;
        visual_state::ObjectOwner object_owner;
        visual_state::ActorOwner actor_owner;
        visual_state::CameraOwner camera_owner;
        WorldDraw current;
        std::int64_t next_tick=-3;
        const auto publish=[&](std::int64_t tick) {
            const auto time=tick*second/60;
            const VisualTime game{1,game_origin+time};
            current=object(game.time_ns);
            const WorldActorPose actor{current.anchor,current.billboard,0x80808080};
            current.visual=std::make_shared<const VisualWorldState>(VisualWorldState{
                game,object_owner.publish(current,game),actor_owner.publish(actor,game),
                camera_owner.publish(current.source.camera)});
            clock.publish(1,game.time_ns,origin+time,period);
        };
        for(unsigned output=0;output<=2*rate;++output) {
            const auto elapsed=std::int64_t(output)*second/rate;
            while(next_tick*second/60<=elapsed+early)publish(next_tick++);
            const auto sampled_time=clock.sample(host_presentation::VisualClock::Clock::time_point(
                std::chrono::nanoseconds(origin+elapsed)));
            const auto sampled=visual_state::evaluate(current,sampled_time.time_ns);
            const auto expected=game_origin+elapsed-period;
            close(sampled.model[3][0],double(expected)*120/second);
            close(sampled.anchor[0],double(expected)*90/second);
            close(sampled.camera.eye[0],double(expected)*60/second);
        }
        assert(next_tick==121); // output rate did not execute additional EE ticks
    }

    // Coalesce writes at one source time, keep prior immutable leases exact,
    // and switch a discontinuity at its event instead of applying it early.
    visual_state::ObjectOwner events;
    auto key0=object(0),key1=object(16'666'666);
    events.publish(key0,{1,0});
    const auto old=events.publish(key1,{1,16'666'666});
    key1.model[3][0]=4;
    auto latest=events.publish(key1,{1,16'666'666});
    auto inspected=key1;old->sample(inspected,8'333'333);close(inspected.model[3][0],1);
    latest->sample(inspected,8'333'333);close(inspected.model[3][0],2);
    key1.model[3][0]=1000;
    latest=events.publish(key1,{1,33'333'333},true);
    latest->sample(inspected,33'333'332);close(inspected.model[3][0],4);
    latest->sample(inspected,33'333'333);close(inspected.model[3][0],1000);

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

    // Producer progress can compact its live history while the GPU retains
    // an older source. That source still owns its exact immutable interval.
    auto updates=std::make_shared<VisualWorldChannel>();b.visual_updates=updates;
    for(unsigned tick=0;tick<10;++tick) {
        const auto ns=std::int64_t(tick)*16'666'666;
        auto value=object(ns);
        updates->publish(std::make_shared<const VisualWorldState>(VisualWorldState{
            {1,ns},owner.publish(value,{1,ns}),{},{}}));
    }
    close(visual_state::evaluate(b,8'333'333).model[3][0],1);
    updates->publish(far.visual);
    close(visual_state::evaluate(b,8'333'333).model[3][0],1); // different live epoch

    // An EE edit between the reuse probe and a later actor part must not
    // split an image. Independent source resolves and the next display do
    // see the edit, even when the requested timestamp has not advanced.
    {
        auto local=std::make_shared<VisualWorldChannel>();
        auto parent=std::make_shared<VisualWorldChannel>();
        auto draw=object(0);
        draw.visual_updates=local;
        draw.placement_updates=parent;
        const VisualTime time{1,0};
        const auto publish=[&](float x) {
            visual_state::ObjectOwner local_owner;
            auto value=object(0);value.model[3][0]=x;
            local->publish(std::make_shared<const VisualWorldState>(VisualWorldState{
                time,local_owner.publish(value,time,false,1,visual_state::ObjectCurve::model),{},{}}));
            visual_state::ActorOwner actor_owner;
            WorldActorPose actor{{x+1,0,0,1},{identity[0],identity[1],identity[2]},0x80808080};
            parent->publish(std::make_shared<const VisualWorldState>(VisualWorldState{
                time,{},actor_owner.publish(actor,time),{}}));
        };
        const auto expect=[&](float x) {
            const auto part=visual_state::evaluate(draw,time);
            close(part.model[3][0],x);
            close(part.anchor[0],x+1);
        };
        visual_state::SceneSampler sampler;
        publish(2);
        draw.visual=local->lease();
        draw.placement_visual=parent->lease();
        {
            visual_state::SceneSampleScope output(&sampler);
            expect(2);
            publish(10);
            {
                visual_state::SceneSampleScope physical(nullptr,false);
                expect(10);
            }
            expect(2);
        }
        {
            visual_state::SceneSampleScope output(&sampler);
            expect(10);
        }
        // A lazy execution leaves no ambient sampling scope between a
        // preflight and its eventual recording. Resume the exact pinned
        // observations after unrelated work and a same-timestamp edit.
        sampler.begin({},time.time_ns,visual_state::SceneHistory::visual);
        {
            visual_state::SceneSampleScope preflight(sampler);
            expect(10);
        }
        publish(18);
        {
            visual_state::SceneSampleScope unrelated;
            expect(18);
        }
        try {
            visual_state::SceneSampleScope resumed(sampler);
            expect(10);
            {
                visual_state::SceneSampleScope authored(nullptr,false,{}, {},time.time_ns,
                    visual_state::SceneHistory::authored);
                expect(2);
            }
            expect(10);
            throw 7; // abandoning a recording restores the surrounding scope
        } catch(int value) {assert(value==7);}
        assert(!visual_state::active_scene_sampler);
        sampler.begin({},time.time_ns,visual_state::SceneHistory::visual);
        {
            visual_state::SceneSampleScope next(sampler);
            expect(18);
        }
        // Withdraw both channels, then recycle their publication slots at
        // the same requested time. An empty observation is pinned as well.
        local->publish(nullptr);parent->publish(nullptr);
        {
            visual_state::SceneSampleScope output(&sampler);
            expect(2);
            publish(26);publish(34);publish(42);
            expect(2);
        }
        {
            visual_state::SceneSampleScope output(&sampler);
            expect(42);
        }
        sampler.reset();
        close(visual_state::evaluate(draw,time).model[3][0],42);
    }

    // A composed actor observes one complete local publication. An EE turn
    // between two part samples cannot advance the second part independently.
    // A retired chart retains its model and UV; a new chart does not morph it.
    {
        const auto channel=std::make_shared<VisualWorldChannel>();
        const VisualTime first{1,100},second{1,200};
        auto head=object(0),body=object(0),turned=object(0);
        head.actor_local_revision=1;body.actor_local_revision=2;turned.actor_local_revision=3;
        head.model[3][0]=10;body.model[3][0]=30;turned.model[3][0]=-30;
        head.uv_transform={4,8,2,3};body.uv_transform={8,4,20,30};
        turned.uv_transform={-8,4,40,30};
        visual_state::ActorPartOwner head_owner,body_owner,turned_owner;
        const auto capture=[&](WorldDraw &draw,visual_state::ActorPartOwner &owner,VisualTime time) {
            draw.visual_updates=channel;
            draw.visual=std::make_shared<const VisualWorldState>(VisualWorldState{
                time,owner.publish(draw.model,time),{},{}});
        };
        capture(head,head_owner,first);capture(body,body_owner,first);
        const auto original_head=head,original_body=body;
        const auto publish=[&](VisualTime time,ActorPartCurves parts) {
            channel->publish(std::make_shared<const VisualWorldState>(VisualWorldState{
                time,{},{},{},{},std::make_shared<const ActorPartCurves>(std::move(parts))}));
        };
        publish(first,{{1,INT64_MAX,head.visual->object},{2,INT64_MAX,body.visual->object}});
        {
            visual_state::SceneSampleScope scope;
            close(visual_state::evaluate(original_head,second).model[3][0],10);
            head.model[3][0]=20;body.model[3][0]=60;
            capture(head,head_owner,second);capture(body,body_owner,second);
            publish(second,{{1,INT64_MAX,head.visual->object},{2,INT64_MAX,body.visual->object}});
            close(visual_state::evaluate(original_body,second).model[3][0],30);
        }
        {
            visual_state::SceneSampleScope scope;
            close(visual_state::evaluate(original_head,150).model[3][0],15);
            close(visual_state::evaluate(original_body,150).model[3][0],45);
        }
        capture(turned,turned_owner,second);
        publish(second,{{1,INT64_MAX,head.visual->object},{2,second.time_ns,body.visual->object},
                        {3,INT64_MAX,turned.visual->object}});
        const auto before=visual_state::evaluate(original_body,150);
        close(before.model[3][0],45);assert(before.uv_transform==original_body.uv_transform);
        const auto after=visual_state::evaluate(turned,second);
        close(after.model[3][0],-30);assert(after.uv_transform==turned.uv_transform);
    }

    // Repeated native serials are observations, including a long rest before
    // motion starts. They must advance the beginning of the next segment.
    visual_state::ObjectOwner resting;
    auto still=object(0);resting.publish(still,{1,0},false,1);
    for(unsigned tick=1;tick<=60;++tick)resting.publish(still,{1,std::int64_t(tick)*1'000'000'000/60},false,1);
    auto step=still;step.model[3][0]=2;
    auto after_rest=resting.publish(step,{1,1'016'666'666},false,2);
    after_rest->sample(step,1'008'333'333);close(step.model[3][0],1);

    // A source may rewrite the final observation more than once. Both
    // writes interpolate from the preceding observation, then leases diverge.
    resting.observe({1,1'033'333'332});
    resting.observe({1,1'049'999'998});
    auto replacement=step;replacement.model[3][0]=4;
    auto first_edit=resting.publish(replacement,{1,1'049'999'998},false,3);
    replacement.model[3][0]=8;
    auto second_edit=resting.publish(replacement,{1,1'049'999'998},false,4);
    first_edit->sample(replacement,1'041'666'665);close(replacement.model[3][0],3);
    second_edit->sample(replacement,1'041'666'665);close(replacement.model[3][0],5);

    // Fog and model may acquire different owners on an authored resource
    // change. The first new interval starts at the preceding full source value.
    visual_state::ObjectOwner projected;
    auto observed=object(0);
    observed.fog=4;
    projected.publish(observed,{1,0},false,1,visual_state::ObjectCurve::fog);
    observed.model[3][0]=6;
    const auto fog=projected.publish(observed,{1,10},false,2,visual_state::ObjectCurve::fog);
    auto probe=observed;probe.model[3][0]=77;
    fog->sample(probe,5);close(probe.model[3][0],77);close(probe.fog,4);
    observed.model[3][0]=10;
    const auto model=projected.publish(observed,{1,20},false,3,visual_state::ObjectCurve::model);
    probe.fog=11;
    model->sample(probe,15);close(probe.model[3][0],8);close(probe.fog,11);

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

    // A changed image/atlas/geometry owns a discrete UV mapping event. Do
    // not scroll between unrelated atlas cells while sampling old geometry.
    visual_state::ObjectOwner atlas;
    auto old_cell=object(0),new_cell=object(16'666'666);
    old_cell.image_source={1,0,0};new_cell.image_source={2,0,0};
    old_cell.uv_transform={1,1,2,3};new_cell.uv_transform={2,2,20,30};
    atlas.publish(old_cell,{1,0});
    const auto atlas_curve=atlas.publish(new_cell,{1,16'666'666});
    auto uv=new_cell;atlas_curve->sample(uv,16'666'665);assert(uv.uv_transform==old_cell.uv_transform);
    atlas_curve->sample(uv,16'666'666);assert(uv.uv_transform==new_cell.uv_transform);

    // A real rotation remains orthonormal, including a +/-pi wrap. The
    // expected angle is independent of the quaternion implementation.
    auto turn=[](double degrees) {
        Matrix m=identity;
        const auto angle=degrees*std::numbers::pi/180.;
        m[0][0]=m[1][1]=float(std::cos(angle));
        m[0][1]=float(std::sin(angle));m[1][0]=-m[0][1];
        return m;
    };
    using MotionKind=visual_state::TransformMotion::Kind;
    // A pure displacement may not perturb the authored axes through
    // quaternion reconstruction, even by one bit on a scaled model.
    for (unsigned degrees=1;degrees<=180;++degrees) {
        auto from=turn(degrees);
        for (auto &lane:from[1])lane*=2.f;
        from[0][2]=-0.f;
        auto to=from;
        to[3]={10,-4,2,1};
        const visual_state::ModelSegment segment({1,0},from,{1,100},to,false);
        WorldPose pose;
        segment.sample(pose,50);
        auto expected=from;
        expected[3]={5,-2,1,1};
        assert(!std::memcmp(&pose.model,&expected,sizeof expected));
        assert(segment.motion && segment.motion->kind==MotionKind::translation);
    }
    // A fixed basis alone does not prove a continuous transform. Even when
    // both endpoints share the same invalid axes, delay motion until the cut.
    for(float axis:{0.f,1.f}) {
        auto from=identity;
        from[1]={axis,axis,0,0}; // singular or sheared
        auto to=from;
        to[3][0]=42.f;
        const visual_state::TransformMotion cut;
        assert(cut.at(from,to,.5f)==from && cut.kind==MotionKind::cut);
        assert(cut.at(from,to,1.f)==to);
        // The exact endpoint releases a held transform. An interior
        // float fraction rounded up to 1 used to release it early.
        const visual_state::ModelSegment segment({1,0},from,{1,40'000'000},to,false);
        WorldPose pose;
        segment.sample(pose,39'999'999);
        assert(pose.model==from);
        segment.sample(pose,40'000'000);
        assert(pose.model==to);
    }
    const auto rotated=visual_state::TransformMotion{}.at(turn(170),turn(-170),.5f);
    close(rotated[0][0],-1);close(rotated[0][1],0);
    close(rotated[0][0]*rotated[0][0]+rotated[0][1]*rotated[0][1],1);

    // Publishing immutable segments, even a moving one, does not require
    // rotation/scale decomposition on EE. Exact endpoints and cuts never
    // prepare it. Concurrent interior readers share the same coefficients.
    {
        const auto a=turn(170),b=turn(-170);
        const visual_state::ModelSegment segment({1,0},a,{1,100},b,false);
        const visual_state::ModelSegment cut({1,0},a,{1,100},b,true);
        WorldDraw first,last;
        segment.sample(first,0);segment.sample(last,100);
        assert(first.model==a && last.model==b && segment.motion &&
               segment.motion->kind==MotionKind::unprepared);
        cut.sample(first,50);cut.sample(last,100);
        assert(first.model==a && last.model==b && cut.motion &&
               cut.motion->kind==MotionKind::unprepared);
        std::latch readers(2);
        Matrix concurrent[2];
        const auto read=[&](unsigned i) {
            WorldDraw draw;
            readers.arrive_and_wait();
            segment.sample(draw,50);
            concurrent[i]=draw.model;
        };
        std::thread reader(read,0);
        read(1);reader.join();
        assert(concurrent[0]==rotated && concurrent[1]==rotated &&
               segment.motion->kind==MotionKind::rotation);
        // The exact authored signed zero is kept for stationary bases.
        WorldActorPose a_pose{{0,0,0,1},{a[0],a[1],a[2]},0x80808080};
        auto b_pose=a_pose;b_pose.billboard={b[0],b[1],b[2]};
        const visual_state::ActorSegment actor_segment({1,0},a_pose,{1,100},b_pose,false,
            visual_state::ActorSegment::orientation);
        assert(actor_segment.at(100).pose.billboard==b_pose.billboard &&
               actor_segment.orientation_motion && actor_segment.orientation_motion->kind==MotionKind::unprepared);
        const auto sampled=actor_segment.at(50).pose.billboard;
        assert((sampled==Basis{rotated[0],rotated[1],rotated[2]}) &&
               actor_segment.orientation_motion->kind==MotionKind::rotation);
    }

    // The camera uses the same shortest arc in either sampling order.
    {
        auto from=camera(0,1),to=camera(100,2);
        const auto a=turn(170),b=turn(-170);
        from.axes={a[0],a[1],a[2]};
        to.axes={b[0],b[1],b[2]};
        from.view=scene_camera::view_from_pose(from.axes,from.eye,from.bias_zoom);
        to.view=scene_camera::view_from_pose(to.axes,to.eye,to.bias_zoom);
        const visual_state::CameraSegment camera_turn(from,to,false);
        for(int time:{75,25,50}) {
            const auto view=camera_turn.sample(time);
            const auto expected=turn(170+.2*time);
            close(view.axes[0][0],expected[0][0]);
            close(view.axes[0][1],expected[0][1]);
            assert(view.view==scene_camera::view_from_pose(view.axes,view.eye,view.bias_zoom));
        }
        assert(camera_turn.sample(0)==from && camera_turn.sample(100)==to);
    }

    // Two fractional readers may first touch the same wrapping particle
    // turn at different phases. A new endpoint at the same time owns its
    // own direction, leaving the old lease unchanged.
    {
        const auto heading=[&](double degrees) {
            const auto m=turn(degrees);
            return Vector{4,5,m[0][0],m[0][1]};
        };
        WorldDraw first,last;
        first.particle.extent_rotation=heading(170);
        last.particle.extent_rotation=heading(-170);
        visual_state::ObjectOwner owner;
        owner.publish(first,{1,0});
        const auto original=owner.publish(last,{1,100});
        last.particle.extent_rotation=heading(150);
        const auto edited=owner.publish(last,{1,100});
        std::latch readers(2);
        const auto read=[&](int time,double degrees) {
            WorldPose pose;
            readers.arrive_and_wait();
            original->sample(pose,time);
            const auto expected=heading(degrees);
            close(pose.particle.extent_rotation[2],expected[2]);
            close(pose.particle.extent_rotation[3],expected[3]);
        };
        std::thread reader(read,25,175.);
        read(75,-175.);reader.join();
        WorldPose pose;
        edited->sample(pose,50);
        close(pose.particle.extent_rotation[2],heading(160)[2]);
        close(pose.particle.extent_rotation[3],heading(160)[3]);
        original->sample(pose,100);
        assert(pose.particle.extent_rotation==heading(-170));
    }

    // Non-interpolable transforms are discrete events, not early jumps.
    auto singular=identity;singular[0][0]=0;
    auto reflected=identity;reflected[0][0]=-1;
    const visual_state::TransformMotion scale_cut,reflection_cut;
    assert(scale_cut.at(identity,singular,.5f)==identity);
    assert(scale_cut.at(identity,singular,1.f)==singular);
    assert(reflection_cut.at(identity,reflected,.5f)==identity);
    assert(reflection_cut.at(identity,reflected,1.f)==reflected);

    // Re-evaluate the same immutable room after the sampled camera moves.
    {
        const auto point=std::make_shared<WorldGeometry>();
        point->count=1;
        const RoomPlacement left{{0,0,point},{320,224,0,1}},right{{0,0,point},{1000,224,0,1}};
        RoomVisibility room({left,right});
        auto view=camera(0);
        view.view=identity;
        view.projection=identity;
        view.projection[0][0]=view.projection[1][1]=view.projection[3][3]=1024;
        const Basis basis{identity[0],identity[1],identity[2]};
        auto aperture=RoomAperture::make(view,basis,{640,448,1.f},{0,0});
        assert(aperture);
        assert((*room.sample(*aperture)==std::vector<std::uint8_t>{1,0}));
        view.view[3][0]=-680;
        aperture=RoomAperture::make(view,basis,{640,448,1.f},{0,0});
        assert(aperture);
        assert((*room.sample(*aperture)==std::vector<std::uint8_t>{0,1}));
        assert(RoomVisibility({}).sample(*aperture)->empty());
        // A padded last subtree is wholly inside, while an uncertifiable
        // sibling must not hide a small child that can still be rejected.
        view.view=identity;
        aperture=RoomAperture::make(view,basis,{640,448,1.f},{0,0});
        assert(aperture);
        auto huge=right,unknown=right,upper=left,edge=left;
        huge.anchor={1e9f,224,0,1};
        unknown.anchor[3]=0;
        upper.anchor={320,-10,0,1};
        edge.anchor={640.25f,224,0,1};
        assert((*RoomVisibility({huge,right,unknown,upper,edge,left,left}).sample(*aperture)==
                std::vector<std::uint8_t>{1,0,1,0,1,1,1}));
    }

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
        value.actor_opacity=std::uint8_t(16+part);
        value.placement_visual=placement;
        const auto sampled=visual_state::evaluate(value,8'333'333);
        close(sampled.anchor[0],3);close(sampled.model[3][0],part);
        assert(sampled.tint>>24==value.actor_opacity);
    }
    from.billboard[0][1]=.001f;from.billboard[1][0]=-0.f;
    auto signed_zero=from;signed_zero.billboard[1][0]=0.f;
    visual_state::ActorSegment exact({1,0},from,{1,10},signed_zero,false,visual_state::ActorSegment::orientation);
    auto endpoint=object(10);exact.sample(endpoint,10);
    assert(std::signbit(endpoint.billboard[1][0]) && endpoint.billboard[0][1]==.001f);

    // Authored skeletal sampling and weighted inverse-bind composition do
    // not quantize to the source publication or modify shared program state.
    auto animated=object(0);
    animated.animation=std::make_shared<AnalyticAnimation>();animated.animation_joint=1;
    auto program=std::make_shared<WorldModelState>();
    auto skin=std::make_shared<WorldSkin>();
    program->skin=skin;
    skin->joints[2]={animated.animation,0,identity};
    skin->joints[2].inverse_bind[3][0]=5;
    animated.program=program;
    const auto sampled=visual_state::evaluate(animated,123'456'789);
    close(sampled.model[3][0],123'456'789.*42/1e9+1);
    assert(sampled.normal && sampled.skin);
    close((*sampled.skin)[2][3][0],123'456'789.*42/1e9+5);
    assert(animated.model==object(0).model && skin->matrices[2][3][0]==0);
    animated.animation_joint=9;
    bool rejected=false;
    try {visual_state::evaluate(animated,0);}catch(const std::runtime_error &) {rejected=true;}
    assert(rejected);
    std::cout<<"visual owners: arbitrary output rates, camera/actor phases, cuts, leases and authored joints PASS\n";
}
