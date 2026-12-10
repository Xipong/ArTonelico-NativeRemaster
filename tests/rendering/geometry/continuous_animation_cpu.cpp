#include "at1_hip_game_pose.hpp"
#include "at1/hse_morph.hpp"
#include <barrier>
#include <cmath>
#include <latch>
#include <limits>
#include <thread>
#include <iostream>
#include <stdexcept>

namespace {
using namespace ps2::hip_pose;
unsigned checks{};
void near(float actual,double expected,const char *label) {
    ++checks;
    if(std::abs(actual-expected)>2e-5*std::max(1.,std::abs(expected))) {
        std::cerr<<label<<": "<<actual<<" != "<<expected<<'\n';
        throw std::runtime_error(label);
    }
}
LocalJoint initial() {return {{13,17,19,1},{0,0,0,0},{1,1,1,0}};}
Track translation(Interpolation mode) {
    Track out;
    out.interpolation=mode;out.group={true,false,false};out.ordered=true;
    out.times={0,4};
    if(!out.cubic())out.set_keys({{0,0,0,1},{8,-4,12,1}});
    return out;
}
void independent_coefficient_publication() {
    ps2::visual_state::CoefficientChannel<int> channel;
    auto first=std::make_shared<const int>(1);
    std::weak_ptr<const int> original=first;
    channel.publish(std::move(first));
    std::latch pinned(1),prepared(1),release_reader(1),release_writer(1);
    std::shared_ptr<const int> snapshot;
    std::thread reader([&] {
        snapshot=channel.lease([&]() noexcept {pinned.count_down();release_reader.wait();});
    });
    pinned.wait();
    std::thread writer([&] {
        channel.publish(std::make_shared<const int>(2),[&]() noexcept {prepared.count_down();release_writer.wait();});
    });
    prepared.wait();
    near(*channel.lease(),1,"stopped writer hid the current coefficients");
    channel.publish(nullptr);
    near(!channel.lease() && !original.expired(),1,"retirement waited for a paused reader or dropped its pin");
    for(int i=3;i<256;++i) {
        std::weak_ptr<const int> previous=channel.lease();
        channel.publish(std::make_shared<const int>(i));
        near(*channel.lease()==i && previous.expired(),1,"a stopped peer retained unrelated coefficient generations");
    }
    release_writer.count_down();writer.join();
    near(*channel.lease(),2,"concurrent writers did not publish in exchange order");
    release_reader.count_down();reader.join();
    near(*snapshot,1,"reader lost the exact publication pinned before a reset");
    snapshot.reset();
    near(original.expired(),1,"retired coefficients survived the final lease");

    // Destruction can itself run arbitrary owner code. It may not keep the
    // exchange, or a slot already in use for a newer value, locked.
    std::latch deleting(1),release_deleter(1);
    channel.publish(std::shared_ptr<const int>(new int(257),[&](const int *value) {
        deleting.count_down();release_deleter.wait();delete value;
    }));
    std::thread retiring([&]{channel.publish(std::make_shared<const int>(258));});
    deleting.wait();
    near(*channel.lease(),258,"a stopped deleter blocked admission of the new version");
    channel.publish(std::make_shared<const int>(259));
    near(*channel.lease(),259,"a stopped deleter blocked a second writer");
    release_deleter.count_down();retiring.join();

    auto owner=std::make_shared<const int>(260);
    std::weak_ptr<const int> aliased=owner;
    channel.publish(std::shared_ptr<const int>(owner,nullptr));owner.reset();
    auto null_alias=channel.lease();
    near(!null_alias && !aliased.expired(),1,"an owning null alias lost its control block");
    channel.publish(nullptr);null_alias.reset();
    near(aliased.expired(),1,"empty publication retained an owning null alias");
}
void concurrent_coefficient_readers() {
    struct Value {
        std::atomic<unsigned> &retired;
        unsigned sequence,complement;
        Value(std::atomic<unsigned> &count,unsigned i):retired(count),sequence(i),complement(~i) {}
        ~Value(){retired.fetch_add(1,std::memory_order_relaxed);}
    };
    std::atomic<unsigned> retired{},errors{};
    ps2::PublishedLease<Value> channel;
    std::barrier start(6);
    std::array<std::thread,6> threads;
    for(unsigned n=0;n<threads.size();++n)threads[n]=std::thread([&,n] {
        start.arrive_and_wait();
        for(unsigned i=0;i<2000;++i) {
            if(n<2)channel.publish(std::make_shared<const Value>(retired,2000*n+i));
            else if(auto value=channel.lease();value && value->sequence!=~value->complement)++errors;
        }
    });
    for(auto &thread:threads)thread.join();
    channel.publish(nullptr);
    near(errors.load()==0 && retired.load()==4000,1,"concurrent slot reuse corrupted or retained a version");
}
void curves() {
    auto linear=translation(Interpolation::linear);
    auto step=translation(Interpolation::step);
    auto hermite=translation(Interpolation::hermite);
    auto bezier=translation(Interpolation::bezier);
    hermite.set_keys({{0,8,2,4},{0,0,0,0},{0,0,0,0}});
    bezier.set_keys({{0,2,6,8},{0,0,0,0},{0,0,0,0}});
    for(double frame:{0.,.125,.7,1.,1.5,2.,2.875,3.9,4.}) {
        auto value=initial();linear.sample(value,frame);
        near(value.translation[0],2*frame,"fractional linear translation");
        near(value.translation[1],-frame,"fractional linear signed translation");
        near(value.euler[0],0,"unkeyed Euler channel");
        near(value.scale[0],1,"unkeyed scale channel");
        step.sample(value,frame);near(value.translation[0],0,"authored step stays discrete");
        const auto t=frame/4.,u=1.-t;
        hermite.sample(value,frame);
        near(value.translation[0],8*(-2*t*t*t+3*t*t)+2*(t*t*t-2*t*t+t)+4*(t*t*t-t*t),
             "fractional authored Hermite tangents");
        bezier.sample(value,frame);
        near(value.translation[0],6*u*u*t+18*u*t*t+8*t*t*t,"fractional authored Bezier controls");
    }
}
void cubic_publication_without_reader_join() {
    // Suspend the first builder after observing an unprepared interval.
    // EE must publish the same value before the graphics owner resumes.
    CubicIntervalCache cache(2);
    std::latch computing(1),resume(1);
    const Vector *graphics=nullptr;
    const auto build=[] {
        auto value=std::make_unique<Vector[]>(1);
        value[0]={1,2,3,4};
        return value;
    };
    std::thread render([&] {
        graphics=cache.get(0,[&] {
            computing.count_down();
            resume.wait();
            return build();
        });
    });
    computing.wait();
    const auto *ee=cache.get(0,build);
    resume.count_down();
    render.join();
    if(ee!=graphics || ee[0]!=Vector{1,2,3,4})
        throw std::runtime_error("competing cubic readers did not retain the same immutable interval");
    const auto *reused=cache.get(0,[]()->std::unique_ptr<Vector[]> {
        throw std::runtime_error("published interval rebuilt");
    });
    if(reused!=ee || cache.get(1,build)==ee)
        throw std::runtime_error("cubic cache did not keep separate interval ownership");

    for(const auto mode:{Interpolation::hermite,Interpolation::bezier}) {
        auto track=translation(mode);
        track.set_keys({{0,8,2,4},{0,1,0,0},{1,0,1,0}});
        auto reference=translation(mode);
        reference.set_keys({{0,8,2,4},{0,1,0,0},{1,0,1,0}});
        std::barrier start(4);
        std::atomic<bool> matches{true};
        const auto reader=[&] {
            start.arrive_and_wait();
            for(unsigned i=0;i<512;++i) {
                auto a=initial(),b=initial();
                const auto frame=double(i%127)*4./127.;
                track.sample(a,frame);reference.sample(b,frame);
                if(std::memcmp(&a,&b,sizeof(a)))matches.store(false,std::memory_order_relaxed);
            }
        };
        std::thread first(reader),second(reader),third(reader);
        reader();first.join();second.join();third.join();
        if(!matches.load())throw std::runtime_error("parallel cubic evaluation changed authored words");
    }
}

void sparse_visual_channel_ownership() {
    constexpr unsigned count=4096;
    auto first=translation(Interpolation::linear);
    auto second=first;second.joint=17;
    auto scale=second;scale.group={false,false,true};
    scale.set_keys({{1,1,1,0},{3,3,3,0}});
    auto last=first;last.joint=count-1;
    const auto clip=std::make_shared<const AnimationClip>(std::vector{first,second,scale,last},count);
    const ps2::scene_source::VisualTime begin{3,0},end{3,100'000'000};
    const AnimationClock clock{clip,end,0,1,60.};
    JointChannels channels;
    channels.animation=clock;
    channels.clip_sample.assign(count,initial());
    clip->sample(clock.frame,channels.clip_sample);
    channels.rows.resize(count);
    for(unsigned i=0;i<count;++i)channels.rows[i].local=channels.clip_sample[i];
    if(channels.visual_ownership().size()!=0)
        throw std::runtime_error("unchanged source prepared dense visual ownership");

    auto change=channels.rows[17].local;
    change.translation[0]+=11;change.scale[0]+=3;
    channels.replace(17,change);
    change=channels.rows[count-1].local;
    change.translation[1]-=5;
    channels.replace(count-1,change);
    change=channels.rows[6].local;change.euler[2]=.75f;
    channels.replace(6,change);
    change=channels.rows[0].local;change.translation[0]+=12;
    channels.replace(0,change);
    channels.replace(0,channels.clip_sample[0]);

    auto sparse=channels.visual_ownership();
    if(sparse.size()!=2)throw std::runtime_error("visual ownership retained non-distinct source edits");
    std::vector<LocalJoint> source;
    source.reserve(count);
    for(unsigned i=0;i<count;++i) {
        const auto &local=channels.rows[i].local,&anime=channels.clip_sample[i];
        const auto &keyed=clip->keyed_channels(i);
        const std::array expected{!keyed[0] || local.translation!=anime.translation,
            !keyed[1] || local.euler!=anime.euler,!keyed[2] || local.scale!=anime.scale};
        if(sparse.fields(*clip,i,local)!=expected)
            throw std::runtime_error("sparse source edits disagreed with full authored comparison");
        source.push_back(local);
    }

    const auto topology=std::make_shared<const SkeletonTopology>(std::initializer_list<HierarchyJoint>{
        {0,~0u,{}},{6,~0u,{}},{17,~0u,{}},{count-1,~0u,{}}});
    const std::vector<JointTransform> exact(count,{identity,identity});
    const std::vector<LocalJoint> previous(count,initial());
    VisualSkeletonPose old_contract(topology,source,exact,identity,0,clock,end,
        std::nullopt,previous,begin,channels.clip_sample);
    VisualSkeletonPose new_contract(topology,source,exact,identity,0,clock,end,
        std::nullopt,previous,begin,{},std::move(sparse));

    // The queued immutable pose must survive the next Anime callback.
    for(auto joint=channels.first_edit;joint!=~0u;joint=channels.rows[joint].next_edit) {
        auto local=channels.rows[joint].local;
        const auto &anime=channels.clip_sample[joint];
        const auto &keyed=clip->keyed_channels(joint);
        if(keyed[0])local.translation=anime.translation;
        if(keyed[1])local.euler=anime.euler;
        if(keyed[2])local.scale=anime.scale;
        channels.apply_animation(joint,local);
    }
    channels.first_edit=~0u;channels.clip_sample_revision=channels.revision;
    if(channels.visual_ownership().size()!=0)
        throw std::runtime_error("next Anime callback left a stale visual owner");

    // An untouched non-reflexive floating key still has the same owner as
    // under the original full comparison (NaN != NaN). The source need not
    // walk every channel to discover this corner case.
    auto nonfinite=channels.rows[0].local;
    nonfinite.translation[0]=std::numeric_limits<float>::quiet_NaN();
    channels.rows[0].local=channels.clip_sample[0]=nonfinite;
    const auto nonfinite_owner=channels.visual_ownership();
    if(nonfinite_owner.size()!=0 || !nonfinite_owner.fields(*clip,0,nonfinite)[0])
        throw std::runtime_error("sparse ownership changed non-reflexive source comparison");

    SkeletonSample cache;
    Matrix world{},normal{};
    if(!new_contract.sample_cached(cache,50'000'000,count-1,world,normal) || cache.clocks_ready)
        throw std::runtime_error("source-owned joint prepared unused Anime clocks");
    if(!new_contract.sample_cached(cache,50'000'000,0,world,normal) || !cache.clocks_ready)
        throw std::runtime_error("selected animated joint lost its Anime clocks");
    if(!new_contract.sample_cached(cache,60'000'000,17,world,normal) || cache.clocks_ready)
        throw std::runtime_error("new source-owned sample reused the previous clock preparation");
    for(const std::int64_t time:{0,25'000'000,50'000'000,100'000'000,150'000'000}) {
        for(const auto joint:{0u,6u,17u,count-1}) {
            Matrix expected_world{},expected_normal{};
            if(!old_contract.sample(time,joint,expected_world,expected_normal) ||
               !new_contract.sample(time,joint,world,normal) ||
               expected_world!=world || expected_normal!=normal)
                throw std::runtime_error("sparse ownership changed the retained pose");
        }
    }
}

void arbitrary_rates() {
    AnimationClip clip({translation(Interpolation::linear)},1);
    for(double rate:{70.,73.,117.,144.,165.,170.,239.76}) {
        for(unsigned output=0;output<1000;++output) {
            const auto time=output/rate,frame=time*60.;
            std::array joints{initial()};clip.sample(frame,joints);
            near(joints[0].translation[0],2*std::fmod(frame,4.),"render frequency changed game speed");
        }
    }
    std::array joints{initial()};clip.sample(-.25,joints);
    near(joints[0].translation[0],7.5,"previous time wraps within the authored clip");
}
void source_order() {
    auto first=translation(Interpolation::linear);
    first.times={0,10};first.set_keys({{0,0,0,1},{10,0,0,1}});
    auto second=first;second.joint=1;second.times={0,6};second.set_keys({{0,0,0,1},{6,0,0,1}});
    auto last=first;last.group={false,false,true};last.set_keys({{1,1,1,0},{11,11,11,0}});
    AnimationClip clip({first,second,last},2);
    std::array joints{initial(),initial()};clip.sample(17.5,joints);
    near(joints[0].translation[0],7.5,"first track receives first cursor reduction");
    near(joints[1].translation[0],1.5,"later joint receives the authored reduced cursor");
    near(joints[0].scale[0],2.5,"later channel keeps graph ordering");
    auto repeat=first;repeat.joint=2;
    auto empty=first;empty.times.clear();empty.set_keys({});
    auto stepped=repeat;stepped.interpolation=Interpolation::step;
    auto unordered=second;unordered.ordered=false;unordered.times={7,2};
    AnimationClip mixed({first,repeat,repeat,stepped,second,unordered,unordered,last,empty,repeat},3);
    for(double frame:{-100.25,-1e-28,-0.,0.,7.5,17.5,300.}) {
        std::array expected{initial(),initial(),initial()};
        auto native_frame=frame;
        for(const auto &track:mixed.tracks) {
            native_frame=mixed.wrap(native_frame,track.times.empty() ? 0u : track.times.back());
            track.sample(expected[track.joint],native_frame);
        }
        std::array bulk{initial(),initial(),initial()};
        mixed.sample(frame,bulk);
        if(std::memcmp(bulk.data(),expected.data(),sizeof(bulk)))
            throw std::runtime_error("clip changed a shared authored key interval");
        std::vector<double> clocks;
        mixed.visual_clocks(frame,clocks);
        AnimationClip::IntervalCache interval;
        for(unsigned joint=0;joint<expected.size();++joint) {
            auto actual=initial();
            mixed.sample_joint(joint,clocks,actual,interval);
            if(std::memcmp(&expected[joint],&actual,sizeof(actual)))
                throw std::runtime_error("sparse clip lost a preceding track's cursor reduction");
        }
    }

}

void hierarchy() {
    constexpr double pi=3.14159265358979323846;
    auto turn=translation(Interpolation::linear);
    turn.joint=1;turn.group={false,true,false};turn.times={0,120};
    turn.set_keys({{0,0,0,0},{0,0,float(2*pi),0}});
    auto clip=std::make_shared<AnimationClip>(std::vector{turn},2);
    const auto order=std::make_shared<const SkeletonTopology>(
        std::initializer_list<HierarchyJoint>{{1,~0u,{1,0,0,1}},{0,1,{}}});
    std::vector<LocalJoint> local(2,LocalJoint{{0,0,0,1},{0,0,0,0},{1,1,1,0}});
    local[0].translation={2,0,0,1};clip->sample(30u,local);
    std::vector<JointTransform> exact(2,JointTransform{identity,identity});
    exact[0].world[3]={1,1,0,1};exact[1].world[3]={1,-1,0,1};
    AnimationClock clock{clip,{1,500'000'000},0,30,60.};
    VisualSkeletonPose pose(order,local,exact,identity,512,clock,{1,500'000'000});
    Matrix world{},normal{};
    for(double rate:{70.,117.,144.,165.,170.}) {
        for(unsigned sample=0;sample<60;++sample) {
            const auto ns=std::int64_t(sample*1.e9/rate);
            if(!pose.sample(ns,0,world,normal))throw std::runtime_error("lost visual skeleton joint");
            const auto angle=pi*double(ns)/1.e9;
            near(world[3][0],1+std::cos(angle),"hierarchy follows rotation around the author pivot");
            near(world[3][1],std::sin(angle),"child follows curved skeletal motion");
            near(std::hypot(world[3][0]-1.f,world[3][1]),1,"bone length is independent of output rate");
        }
    }
    if(!pose.sample(500'000'000,0,world,normal) || world!=exact[0].world || normal!=exact[0].normal)
        throw std::runtime_error("source pose is not bit-exact");
    if(pose.sample(500'000'000,9,world,normal))throw std::runtime_error("invalid joint accepted");
    clock.rate=0.;VisualSkeletonPose paused(order,local,exact,identity,512,clock,{1,500'000'000});
    paused.sample(9'000'000'000,0,world,normal);
    if(world!=exact[0].world)throw std::runtime_error("paused source clock advanced on render");
    clock.rate=60.;clock.start_ns=500'000'000;
    VisualSkeletonPose seek(order,local,exact,identity,512,clock,{2,500'000'000});
    seek.sample(0,0,world,normal);
    if(world!=exact[0].world)throw std::runtime_error("seek evaluated before the new author origin");
    // Both the clip and local input outlive neither the publication nor the
    // renderer. A later source edit cannot change an already queued pose.
    local[0].translation[0]=100;
    pose.sample(250'000'000,0,world,normal);
    near(world[3][0],1+std::cos(pi/4),"source mutation changed a retained visual binding");
}

void compound_procedural_rotation() {
    // Different Euler triples can encode the same local orientation. A
    // visual pose must not invent a turn between two such source poses.
    constexpr double pi=std::numbers::pi_v<double>;
    constexpr ps2::scene_source::VisualTime begin{39,0},end{39,16'666'667};
    const auto topology=std::make_shared<const SkeletonTopology>(std::initializer_list<HierarchyJoint>{
        {0,~0u,{}},{1,0,{}}});
    const LocalJoint rest{{0,0,0,1},{0,0,0,0},{1,1,1,0}};
    std::vector<LocalJoint> from(2,rest);
    from[1].translation[0]=2;
    for(unsigned order:{64u,128u,256u,512u,1024u,2048u}) {
        for(bool equivalent:{false,true}) {
            auto to=from;
            to[0].euler=equivalent ? Vector{float(pi),float(pi),float(pi),0} :
                Vector{float(pi/2),float(pi/2),0,0};
            const auto first=compose_joint(from[0],{},identity,identity,order);
            const auto last=compose_joint(to[0],{},identity,identity,order);
            const auto child=compose_joint(to[1],{},last.world,last.normal,order);
            const auto pose=std::make_shared<VisualSkeletonPose>(topology,to,
                std::vector<JointTransform>{last,child},identity,order,AnimationClock{},end,
                std::nullopt,from,begin);
            ps2::scene_source::WorldDraw draw;
            draw.animation=pose;draw.animation_joint=0;
            auto program=std::make_shared<ps2::scene_source::WorldModelState>();
            auto skin=std::make_shared<ps2::scene_source::WorldSkin>();
            skin->joints[0]={pose,1,identity,{39,-1}};
            program->skin=skin;draw.program=program;
            for(unsigned step=0;step<=8;++step) {
                const auto time=end.time_ns*step/8;
                const auto result=ps2::visual_state::evaluate(draw,{39,time});
                if(!result.skin)throw std::runtime_error("compound rotation lost its child skin");
                const auto &m=result.model;
                if(step==0 && m!=first.world)throw std::runtime_error("left procedural pose changed");
                if(step==8 && m!=last.world)throw std::runtime_error("right procedural pose changed");
                if(step==8 && (*result.skin)[0]!=child.world)throw std::runtime_error("right skin pose changed");
                const auto expected_angle=equivalent ? 0. : (2*pi/3)*double(time)/end.time_ns;
                near(m[0][0]+m[1][1]+m[2][2],1.+2.*std::cos(expected_angle),
                     "compound procedural orientation did not follow one shortest arc");
                const auto &p=(*result.skin)[0][3];
                near(std::sqrt(p[0]*p[0]+p[1]*p[1]+p[2]*p[2]),2,
                     "compound procedural rotation changed child bone length");
                if(equivalent) {
                    near(p[0],2,"equivalent Euler endpoints invented a child swing");
                    near(p[1],0,"equivalent Euler endpoints invented a child swing");
                    near(p[2],0,"equivalent Euler endpoints invented a child swing");
                }
            }
        }
    }
}

void parent_coefficients() {
    constexpr ps2::scene_source::VisualTime first{9,0},last{9,100};
    auto turn=identity;
    turn[0]={0,1,0,0};turn[1]={-1,0,0,0};
    ParentMotion motion{first,last,identity,turn};
    std::optional<ParentMotion::Coefficients> cache;
    if(motion.sample(-1,cache)!=identity || motion.sample(100,cache)!=turn || cache ||
       ParentMotion{first,last,turn,turn}.sample(50,cache)!=turn || cache ||
       ParentMotion{last,last,identity,turn}.sample(0,cache)!=turn || cache)
        throw std::runtime_error("root cut, stationary or endpoint demanded rotation coefficients");
    const auto mid=motion.sample(50,cache);
    if(!cache)throw std::runtime_error("interior root sample lost its coefficients");
    near(mid[0][0],std::sqrt(.5),"root samples its authored rotation");
    near(mid[0][1],std::sqrt(.5),"root preserves the rotation direction");
    auto reflected=identity;reflected[0][0]=-1;
    const ParentMotion discrete{first,last,turn,reflected};
    if(discrete.sample(50,cache)!=turn || discrete.sample(100,cache)!=reflected)
        throw std::runtime_error("reused reader blended through a reflected root");
    if(motion.sample(50,cache)!=mid)
        throw std::runtime_error("revisiting a previous root used coefficients from another segment");
}

void partial_skin_palettes() {
    const auto topology=std::make_shared<const SkeletonTopology>(std::initializer_list<HierarchyJoint>{
        {2,~0u,{}},{0,2,{1,0,0,1}},{3,2,{}},{1,3,{}}});
    std::vector<LocalJoint> from(5,initial()),to=from;
    std::vector<JointTransform> exact(5,{identity,identity});
    exact[4].world[3]={17,19,23,1}; // Clip row without a reachable Hrchy joint
    for(unsigned j=0;j<from.size();++j)to[j].translation[0]+=float(j+1)*8.f;
    VisualSkeletonPose pose(topology,to,exact,identity,0,{}, {1,8},
                            std::nullopt,from,{1,0});
    Matrix world,normal;
    for(unsigned pass=0;pass<3;++pass) {
        // The time stays fixed when the root changes. Read the leaf before
        // its parent and ask for an already cached sibling again.
        auto root=identity;root[3][0]=float(pass)*9.f;
        auto expected=exact;
        for(const auto &node:topology->order) {
            auto local=from[node.ordinal];
            local.translation[0]+=float(node.ordinal+1)*4.f;
            const auto &parent=node.parent==~0u ? root : expected[node.parent].world;
            const auto &parent_normal=node.parent==~0u ? identity : expected[node.parent].normal;
            expected[node.ordinal]=compose_joint(local,node.pivot,parent,parent_normal,0);
        }
        for(unsigned j:{1u,4u,0u,3u,0u,2u,1u}) {
            if(!pose.sample_under_parent(4,j,world,normal,&root) ||
               world!=expected[j].world || normal!=expected[j].normal)
                throw std::runtime_error("sparse skin palette differs from full hierarchy");
            ++checks;
        }
    }
}

void simultaneous_scene_palettes() {
    constexpr unsigned bones=64;
    constexpr ps2::scene_source::VisualTime first{1,0},last{1,1024};
    std::vector<HierarchyJoint> hierarchy;
    for(unsigned j=0;j<bones;++j)hierarchy.push_back({j,j ? j-1 : ~0u,{}});
    auto order=std::make_shared<const SkeletonTopology>(std::move(hierarchy));
    const LocalJoint rest{{0,0,0,1},{},{1,1,1,0}};
    std::vector<LocalJoint> from(bones,rest),to=from;
    for(auto &local:to)local.translation[0]=4;
    auto root=identity;root[3][0]=64;
    const ParentMotion motion{first,last,identity,root};
    const auto pose=std::make_shared<VisualSkeletonPose>(order,to,
        std::vector<JointTransform>(bones,{identity,identity}),root,0,AnimationClock{},last,motion,from,first);
    const auto timeline=std::make_shared<VisualSkeletonTimeline>(
        std::vector<SkeletonEvent>{{last,pose,motion,false}});
    auto model=std::make_shared<ps2::scene_source::WorldModelState>();
    auto skin=std::make_shared<ps2::scene_source::WorldSkin>();
    model->skin=skin;
    for(unsigned i=0;i<skin->joints.size();++i)
        skin->joints[i]={timeline,bones-i-2,identity};
    ps2::scene_source::WorldDraw draw;
    draw.animation=timeline;draw.animation_joint=bones-1;draw.program=model;
    std::barrier ready(2);
    std::atomic<bool> correct{true};
    const auto sample=[&](std::int64_t start) {
        ps2::visual_state::SceneSampleScope scope;
        for(unsigned i=0;i<256;++i) {
            const auto t=start+128*(i%2);
            ready.arrive_and_wait();
            const auto out=ps2::visual_state::evaluate(draw,{1,t});
            const auto expected=[&](unsigned joint) {return float(t)*(64.f+4.f*float(joint+1))/1024.f;};
            if(out.model[3][0]!=expected(draw.animation_joint) || !out.skin)correct=false;
            else for(unsigned k=0;k<skin->joints.size();++k)
                if((*out.skin)[k][3][0]!=expected(skin->joints[k].joint))correct=false;
        }
    };
    std::thread source(sample,128);
    sample(640);
    source.join();
    if(!correct)throw std::runtime_error("parallel scene readers changed another sample's root or skin palette");
    ++checks;
}

void clip_events() {
    constexpr auto tick=ps2::scene_source::nominal_tick_ns;
    const auto clip=[](float origin) {
        auto track=translation(Interpolation::linear);
        track.times={0,60};track.set_keys({{origin,0,0,1},{origin+60,0,0,1}});
        return std::make_shared<AnimationClip>(std::vector{track},1);
    };
    const auto a=clip(0),b=clip(100),c=clip(200),d=clip(300),e=clip(400);
    const auto order=std::make_shared<const SkeletonTopology>(
        std::initializer_list<HierarchyJoint>{{0,~0u,{}}});
    SkeletonEvents events;AnimationClock clock;
    std::shared_ptr<const VisualSkeletonPose> leaf;
    std::shared_ptr<const ps2::scene_source::WorldAnimation> publication;
    auto root=identity;
    ps2::scene_source::VisualTime previous{7,0};
    const auto publish=[&](auto authored,Word frame,std::int64_t ns,bool external=false,std::uint64_t epoch=7) {
        const ps2::scene_source::VisualTime time{epoch,ns};
        auto parent=identity;parent[3][0]=float(double(ns)*10./tick);
        const ParentMotion motion{previous,time,root,parent};
        clock.publish(authored,frame,time,external);
        std::vector<LocalJoint> local{initial()};authored->sample(frame,local);
        auto exact=identity;exact[3][0]=parent[3][0]+local[0].translation[0];
        leaf=std::make_shared<VisualSkeletonPose>(order,local,
            std::vector<JointTransform>{{exact,identity}},parent,0,clock,time,motion);
        publication=events.publish(leaf,clock,time,motion,false);
        root=parent;previous=time;
    };
    Matrix world{},normal{};
    const auto at=[&](std::int64_t ns,double x,const char *label) {
        if(!publication->sample(ns,0,world,normal))throw std::runtime_error("clip event lost a valid joint");
        near(world[3][0],x,label);
    };
    publish(a,0,0);publish(a,1,tick);
    const std::weak_ptr<const VisualSkeletonPose> old_a=leaf;
    publish(b,0,2*tick);
    auto retained=publication;
    at(tick+tick/2,16.5,"new clip appeared before its source activation or froze the moving root");
    at(2*tick,120,"clip activation did not keep its exact source pose");
    for(double rate:{70.,117.,165.,239.76})for(unsigned output=1;output<100;++output) {
        const auto ns=std::int64_t(output*1.e9/rate);
        if(ns>tick && ns<2*tick)
            at(ns,1.+double(ns-tick)*60./1.e9+double(ns)*10./tick,
               "arbitrary output rate advanced a clip event early");
    }
    publish(b,1,3*tick);at(2*tick+tick/2,125.5,"continued clip lost its activation history");
    publish(b,1,4*tick,true);
    // An observed 1 -> 1 interval has no clip movement. Predicting a
    // forward step here makes the model move backwards at the pause key.
    for(unsigned phase=0;phase<=16;++phase) {
        const auto ns=3*tick+phase*tick/16;
        at(ns,101.+double(ns)*10./tick,"forced clock hold invented a clip step");
    }
    const auto paused=publication;
    at(4*tick,141,"forced clock pause lost its source pose");
    at(4*tick+tick/4,141,"paused extrapolation advanced an unpublished cursor");
    publish(b,2,5*tick,true);
    // A real consecutive cursor advance after a hold is not a seek.
    for(unsigned phase=0;phase<=16;++phase) {
        const auto ns=4*tick+phase*tick/16;
        at(ns,101.+double(ns-4*tick)/tick+double(ns)*10./tick,
           "forced clock resume jumped instead of following the observed step");
    }
    at(5*tick,152,"forced clock resume lost its source pose");
    paused->sample(3*tick+tick/2,0,world,normal);
    near(world[3][0],136,"resume changed a retained hold publication");
    publish(b,8,6*tick);
    at(5*tick+tick/2,157.5,"seek rewrote the preceding animation interval");
    at(6*tick,168,"seek activation did not select the new cursor");
    publish(c,0,6*tick+tick/4);
    publish(d,0,6*tick+tick/2);
    publish(e,0,6*tick+tick/2); // final author at the same timestamp wins
    at(6*tick+3*tick/8,263.875,"multiple clip events in one EE interval lost their order");
    at(6*tick+tick/2,465,"same-time author values were not coalesced");
    publish(e,9,12*tick);
    if(old_a.expired())throw std::runtime_error("source compaction mutated an in-flight animation publication");
    retained->sample(tick+tick/2,0,world,normal);
    near(world[3][0],16.5,"retained animation changed after source event compaction");
    retained.reset();
    if(!old_a.expired())throw std::runtime_error("animation events retained data outside the supported history");
    publish(c,0,0,false,8);
    at(0,200,"new timeline reused a previous epoch's animation event");
}

void reconstructed_hse_cells() {
    namespace morph=::at1::hse_morph;
    constexpr unsigned size=64;
    constexpr morph::Cell a{2,2,12,12},b{20,2,12,12};
    constexpr morph::Pixel red=0x800000ffu,blue=0x80ff0000u;
    std::vector<morph::Pixel> source(size*size);
    const auto draw=[&](morph::Cell cell,unsigned x0,unsigned y0,unsigned h) {
        for(unsigned y=y0;y<y0+h;++y)
            for(unsigned x=x0;x<x0+4;++x)
                source[(cell.y+y)*size+cell.x+x]=x<x0+2 ? red : blue;
    };
    draw(a,1,1,4);draw(b,5,5,6);
    const auto original=source;
    const auto atlas=morph::prepare(source,size,size,a,b);
    if(!atlas || source!=original)throw std::runtime_error("valid HSE pair was not reconstructed or source pixels changed");
    for(unsigned p=0;p<3;++p) {
        const auto [ox,oy]=atlas->origin[p];
        const unsigned x0=2+p,y0=2+p;
        const double bottom=std::lerp(5.,11.,(p+1)*.25);
        unsigned ink=0;
        for(unsigned y=0;y<12;++y)for(unsigned x=0;x<12;++x) {
            const bool inside=y>=y0 && y+.5<bottom && x>=x0 && x<x0+4;
            const auto expected=inside ? (x<x0+2 ? red : blue) : 0u;
            if(atlas->words[(oy+y)*size+ox+x]!=expected)
                throw std::runtime_error("HSE reconstruction ghosted or failed to transport a color feature");
            ink+=inside;
        }
        if(!ink)throw std::runtime_error("intermediate HSE cell disappeared");
    }
    for(unsigned p=0;p<=4;++p)
        if(morph::phase(100,500,100+100*p)!=(p==4 ? 0u : p))
            throw std::runtime_error("HSE source endpoints or prepared phase selection changed");
    source[(b.y+6)*size+b.x+10]=red; // unrelated second run
    if(morph::prepare(source,size,size,a,b))throw std::runtime_error("incompatible silhouette topology was accepted");
    source=original;source[(b.y+6)*size+b.x+6]=0x400000ffu;
    if(morph::prepare(source,size,size,a,b))throw std::runtime_error("unsupported opacity was accepted");
    source=original;source[(b.y-1)*size+b.x]=red;
    if(morph::prepare(source,size,size,a,b))throw std::runtime_error("adjacent atlas cell bleed was accepted");
}

void visual_clip_transitions() {
    constexpr std::int64_t tick=ps2::scene_source::nominal_tick_ns;
    constexpr auto duration=PoseTransition::duration_ns;
    const auto clip=[](float x,float angle,float scale,bool step=false,
                       float dx=1.f,float da=0.f,float ds=0.f) {
        auto position=translation(step ? Interpolation::step : Interpolation::linear);
        position.times={0,120};position.set_keys({{x,0,0,1},{x+120*dx,0,0,1}});
        auto rotation=translation(Interpolation::linear);
        rotation.group={false,true,false};rotation.times={0,120};
        rotation.set_keys({{0,0,angle,0},{0,0,angle+120*da,0}});
        auto size=translation(Interpolation::linear);
        size.group={false,false,true};size.times={0,120};
        size.set_keys({{scale,scale,scale,0},{scale+120*ds,scale+120*ds,scale+120*ds,0}});
        return std::make_shared<AnimationClip>(std::vector{position,rotation,size},1);
    };
    const auto a=clip(0,0,1),b=clip(20,1,2),c=clip(40,-.5f,1.5f),step=clip(90,0,1,true);
    auto topology=std::make_shared<const SkeletonTopology>(std::initializer_list<HierarchyJoint>{{0,~0u,{}}});
    AnimationClock clock;SkeletonEvents events(true);
    std::shared_ptr<const ps2::scene_source::WorldAnimation> publication;
    ps2::scene_source::VisualTime previous{51,0};
    auto root=identity;
    const auto publish=[&](const auto &authored,Word frame,std::int64_t ns,bool cut=false,unsigned epoch=51) {
        const ps2::scene_source::VisualTime time{epoch,ns};
        auto parent=identity;parent[3][0]=float(double(ns)/tick);
        const ParentMotion motion{previous,time,root,parent};
        clock.publish(authored,frame,time,false);
        std::vector<LocalJoint> local{initial()};authored->sample(frame,local);
        const auto exact=compose_joint(local[0],{},parent,identity,0);
        auto pose=std::make_shared<VisualSkeletonPose>(topology,local,
            std::vector<JointTransform>{exact},parent,0,clock,time,motion);
        publication=events.publish(std::move(pose),clock,time,motion,cut);
        root=parent;previous=time;
    };
    const auto sample=[&](std::int64_t time,bool smooth,
                          ps2::visual_state::SceneHistory history=ps2::visual_state::SceneHistory::visual) {
        Matrix world{},normal{};
        {
            ps2::visual_state::SceneSampleScope original(nullptr,false,{}, {},time,ps2::visual_state::SceneHistory::authored);
            publication->sample(time,0,world,normal);
        }
        ps2::visual_state::SceneSampleScope scope(nullptr,false,{}, {},time,history,smooth);
        ps2::scene_source::WorldDraw draw;
        draw.animation=publication;
        auto program=std::make_shared<ps2::scene_source::WorldModelState>();
        auto skin=std::make_shared<ps2::scene_source::WorldSkin>();
        // At an authored timestamp the source palette normally bypasses
        // evaluation. The visual transition must update it with the model.
        skin->matrices[0]=world;
        skin->joints[0]={publication,0,identity,{previous.epoch,time}};
        program->skin=skin;draw.program=program;
        return ps2::visual_state::evaluate(draw,{previous.epoch,time});
    };
    publish(a,0,0);publish(a,1,tick);publish(b,0,2*tick);
    const auto start=2*tick;
    const auto old_publication=publication;
    const auto source=sample(start,false);
    near(source.model[3][0],22,"disabled transition changed authored pose");
    const auto physical=sample(start,true,ps2::visual_state::SceneHistory::authored);
    near(physical.model[3][0],22,"authored scope applied visual transition");
    const auto begin=sample(start,true);
    near(begin.model[3][0],4,"transition did not meet outgoing trajectory");
    near(begin.model[0][0],1,"transition did not preserve outgoing orientation/scale");
    near((*begin.skin)[0][3][0],4,"skin bypassed transition at source time");
    publish(b,1,3*tick);publish(b,2,4*tick);
    const auto middle=start+duration/2;
    const auto eased=sample(middle,true);
    const auto frame=double(middle-start)/tick;
    near(eased.model[3][0],double(middle)/tick+20+frame-9,"pose delta did not decay over absolute game time");
    near(std::hypot(eased.model[0][0],eased.model[0][1]),std::sqrt(2.),"scale transition did not preserve positive log-scale basis");
    near(std::atan2(eased.model[0][1],eased.model[0][0]),.5,"rotation transition did not follow shortest local arc");
    publish(b,3,5*tick);
    const auto end=sample(5*tick,true),plain=sample(5*tick,false);
    if(end.model!=plain.model)throw std::runtime_error("expired transition changed a source pose");
    // Interruption must meet the already corrected pose, not restart from
    // the unmodified outgoing animation. Revisit immutable older publications.
    publish(c,0,6*tick);publish(c,1,7*tick);
    const auto interrupt=7*tick+tick/2;
    const auto before=sample(interrupt,true);
    publish(a,0,interrupt);
    const auto after=sample(interrupt,true);
    near(after.model[3][0],before.model[3][0]+double(interrupt-7*tick)/tick,
         "interrupted transition lost outgoing local correction");
    near(after.model[0][0],before.model[0][0],"interrupted transition lost outgoing rotation");
    const auto latest=publication;publication=old_publication;
    near(sample(start,true).model[3][0],4,"later publication rewrote old transition");
    publication=latest;
    publish(step,0,9*tick);
    near(sample(9*tick,true).model[3][0],99,"authored stepped translation was blended");
    publish(b,0,0,true,52);
    near(sample(0,true).model[3][0],20,"new epoch inherited a prior transition");

    // Zero pose difference but opposite velocities: a displacement-only
    // blend would decide there is nothing to reconstruct. A trajectory
    // bridge must preserve the outgoing derivative and join the incoming
    // derivative at its far end, including orientation and positive scale.
    const auto outgoing=clip(0,0,1,false,2.f,.08f,.02f);
    const auto incoming=clip(4,.16f,1.04f,false,-1.f,-.04f,.01f);
    publish(outgoing,0,0,true,53);
    publish(outgoing,1,tick,false,53);
    const auto change=2*tick;
    constexpr std::int64_t probe=250'000;
    const auto local=[&](std::int64_t ns) {
        const auto m=sample(ns,true).model;
        return std::array<double,3>{double(m[3][0])-double(ns)/tick,
            std::atan2(double(m[0][1]),double(m[0][0])),
            std::hypot(double(m[0][0]),double(m[0][1]))};
    };
    // Parent placement is held outside its known keys. Probe the actual
    // outgoing local channels directly at the retained root instead.
    const auto previous_pose=sample(change-probe,true).model;
    const auto previous_x=double(previous_pose[3][0])-1.;
    const auto previous_angle=std::atan2(double(previous_pose[0][1]),double(previous_pose[0][0]));
    const auto previous_scale=std::hypot(double(previous_pose[0][0]),double(previous_pose[0][1]));
    publish(incoming,0,change,false,53);
    publish(incoming,1,3*tick,false,53);
    const auto first=local(change),next=local(change+probe);
    near(float(first[0]),4,"velocity bridge changed equal endpoint translation");
    near(float(first[1]),.16,"velocity bridge changed equal endpoint rotation");
    near(float(first[2]),1.04,"velocity bridge changed equal endpoint scale");
    const auto check_velocity=[](double before,double after,double expected,const char *label) {
        if(std::abs(after-before)>std::abs(expected)*.06+2.e-5)
            throw std::runtime_error(label);
    };
    check_velocity(first[0]-previous_x,next[0]-first[0],2.*probe/tick,
        "translation derivative snapped at clip switch");
    check_velocity(first[1]-previous_angle,next[1]-first[1],.08*probe/tick,
        "angular derivative snapped at clip switch");
    check_velocity(first[2]-previous_scale,next[2]-first[2],.02*probe/tick,
        "scale derivative snapped at clip switch");
    publish(incoming,2,4*tick,false,53);
    const auto quarter=local(change+duration/4);
    const double phase=.25,frame4=double(duration/4)/tick;
    const double h10=phase*(1-phase)*(1-phase);
    near(float(quarter[0]),4-frame4+3.*duration/tick*h10,
        "intermediate translation did not follow fitted Hermite trajectory");
    publish(incoming,3,5*tick,false,53);
    const auto finish=change+duration;
    const auto left=local(finish-probe),right=local(finish);
    const auto expected=sample(finish,false);
    if(sample(finish,true).model!=expected.model)throw std::runtime_error("velocity bridge missed authored endpoint");
    check_velocity(right[0]-left[0],-double(probe)/tick,double(probe)/tick,
        "translation derivative snapped at bridge end");
}

void irregular_clip_timing() {
    // Drive the same hierarchy publication and scene-sampling path used by
    // retained meshes. The source cursor advances at irregular intervals;
    // output time must not introduce a 60 Hz sawtooth into the local pose.
    auto track=translation(Interpolation::linear);
    track.times={0,120};track.set_keys({{0,0,0,1},{120,0,0,1}});
    const auto clip=std::make_shared<const AnimationClip>(std::vector{track},1);
    const auto order=std::make_shared<const SkeletonTopology>(
        std::initializer_list<HierarchyJoint>{{0,~0u,{}}});
    SkeletonEvents events;
    AnimationClock clock;
    std::shared_ptr<const ps2::scene_source::WorldAnimation> publication;
    ps2::scene_source::VisualTime previous{41,0};
    auto root=identity;
    const auto publish=[&](Word frame,std::int64_t ns) {
        const ps2::scene_source::VisualTime time{41,ns};
        auto parent=identity;parent[3][0]=float(double(ns)/1.e7);
        const ParentMotion motion{previous,time,root,parent};
        clock.publish(clip,frame,time,false);
        std::vector<LocalJoint> local{initial()};clip->sample(frame,local);
        auto exact=identity;exact[3][0]=parent[3][0]+local[0].translation[0];
        auto pose=std::make_shared<VisualSkeletonPose>(order,local,
            std::vector<JointTransform>{{exact,identity}},parent,0,clock,time,motion);
        publication=events.publish(std::move(pose),clock,time,motion,false);
        previous=time;root=parent;
    };
    const auto check=[&](std::int64_t ns,double cursor) {
        ps2::scene_source::WorldDraw draw;
        draw.animation=publication;draw.animation_joint=0;
        auto program=std::make_shared<ps2::scene_source::WorldModelState>();
        auto skin=std::make_shared<ps2::scene_source::WorldSkin>();
        skin->joints[0]={publication,0,identity,{41,-1}};
        program->skin=skin;draw.program=program;
        const auto result=ps2::visual_state::evaluate(draw,{41,ns});
        near(result.model[3][0],double(ns)/1.e7+cursor,
             "scene sample did not follow the observed cursor interval");
        if(!result.skin)throw std::runtime_error("missing sampled skin");
        near((*result.skin)[0][3][0],result.model[3][0],
             "skin and model did not share the observed cursor");
    };
    struct Key { std::int64_t ns; Word frame; };
    constexpr Key keys[]={{0,0},{33'333'333,1},{41'666'666,2},
                          {61'666'666,3},{86'666'666,3},{100'000'000,4}};
    publish(keys[0].frame,keys[0].ns);
    for(unsigned i=1;i<std::size(keys);++i) {
        const auto a=keys[i-1],b=keys[i];
        publish(b.frame,b.ns);
        for(unsigned rate:{120u,144u,165u,240u}) {
            for(std::int64_t output=0;;++output) {
                const auto ns=output*1'000'000'000/rate;
                if(ns>b.ns)break;
                if(ns<a.ns)continue;
                const auto alpha=double(ns-a.ns)/double(b.ns-a.ns);
                check(ns,a.frame+alpha*double(b.frame-a.frame));
            }
        }
        check(a.ns,a.frame);check(b.ns,b.frame);
        check(a.ns+(b.ns-a.ns)/2,
              a.frame+double((b.ns-a.ns)/2)/double(b.ns-a.ns)*(b.frame-a.frame));
    }
    // Two forward callbacks may share one publication timestamp. Keep
    // the previous distinct endpoint and traverse both observed steps.
    publish(5,116'666'667);
    publish(6,116'666'667);
    check(108'333'333,4.+2.*8'333'333/16'666'667);
    check(116'666'667,6);
    // A real cursor seek is still an authored cut, not a long interpolation.
    publish(20,133'333'334);
    check(133'333'334,20);
    check(125'000'000,6.+8'333'333*60./1.e9);
}

void early_publication() {
    constexpr auto tick=ps2::scene_source::nominal_tick_ns;
    const auto clip=std::make_shared<AnimationClip>(); // procedural local channel, no authored track
    const auto order=std::make_shared<const SkeletonTopology>(
        std::initializer_list<HierarchyJoint>{{0,~0u,{}}});
    SkeletonEvents events;AnimationClock clock;
    auto channel=std::make_shared<SkeletonChannel>();
    std::shared_ptr<SkeletonBinding> retained;
    auto old_root=identity;
    auto old_local=initial();old_local.translation={0,0,0,1};
    ps2::scene_source::VisualTime previous{11,0};
    for(unsigned source=0;source<24;++source) {
        const ps2::scene_source::VisualTime time{11,source*tick};
        auto root=identity;root[3][0]=float(double(time.time_ns)*100./1.e9);
        auto local=old_local;local.translation[0]=float(double(time.time_ns)*30./1.e9);
        auto exact=identity;exact[3][0]=root[3][0]+local.translation[0];
        const ParentMotion motion{previous,time,old_root,root};
        clock.publish(clip,source,time,false);
        auto pose=std::make_shared<VisualSkeletonPose>(order,std::vector{local},
            std::vector<JointTransform>{{exact,identity}},root,0,clock,time,motion,
            std::vector{old_local},previous);
        const auto publication=events.publish(std::move(pose),clock,time,motion,false);
        const auto snapshot=std::make_shared<const SkeletonPublication>(SkeletonPublication{time,publication});
        channel->publish(snapshot);
        if(source==1)retained=std::make_shared<SkeletonBinding>(channel,snapshot);
        if(source>=2)for(double fraction:{0.,.125,.4,.75,1.,1.5,2.}) {
            // A producer may post before its paced deadline. VisualClock can
            // request up to two known EE periods behind the newest key.
            const auto ns=time.time_ns-std::int64_t(fraction*tick);
            Matrix world{},normal{};
            if(!publication->sample(ns,0,world,normal))throw std::runtime_error("early visual key unavailable");
            near(world[3][0],double(ns)*130./1.e9,
                 "early publication clamped a root/procedural channel to the newest segment");
            if(!retained->sample(ns,0,world,normal))throw std::runtime_error("omitted draw lost its hierarchy owner");
            near(world[3][0],double(ns)*130./1.e9,
                 "a culled hierarchy update did not reach its retained resource binding");
        }
        old_root=root;old_local=local;previous=time;
    }
    Matrix world{},normal{};
    retained->sample(tick/2,0,world,normal);
    near(world[3][0],double(tick/2)*130./1.e9,
         "a producer stall replaced the retained image's earlier immutable animation");
    channel->publish(std::make_shared<const SkeletonPublication>(SkeletonPublication{
        {12,0},channel->lease()->pose}));
    retained->sample(tick/3,0,world,normal);
    near(world[3][0],double(tick/3)*130./1.e9,
         "a new epoch replaced an already retained skeleton binding");
}

void same_time_publications() {
    // Deterministically interleave a source publication with the model draw.
    // Its skin entries must use the same acquired pose, while a later draw
    // at the identical game time must observe the final source publication.
    struct PublishingPose final : ps2::scene_source::WorldAnimation {
        float x;
        std::shared_ptr<SkeletonChannel> channel;
        std::shared_ptr<const SkeletonPublication> next;
        mutable bool published{};
        mutable unsigned samples{};
        explicit PublishingPose(float value):x(value) {}
        bool sample(std::int64_t,unsigned joint,Matrix &world,Matrix &normal) const override {
            if(joint)return false;
            ++samples;
            world=normal=identity;world[3][0]=x;
            if(next && !published) {published=true;channel->publish(next);}
            return true;
        }
    };
    constexpr ps2::scene_source::VisualTime time{19,10'000'000};
    auto channel=std::make_shared<SkeletonChannel>();
    auto before=std::make_shared<PublishingPose>(1),after=std::make_shared<PublishingPose>(2);
    const auto first=std::make_shared<const SkeletonPublication>(SkeletonPublication{time,before});
    before->channel=channel;
    before->next=std::make_shared<const SkeletonPublication>(SkeletonPublication{time,after});
    channel->publish(first);
    const auto binding=std::make_shared<SkeletonBinding>(channel,first);
    auto program=std::make_shared<ps2::scene_source::WorldModelState>();
    auto skin=std::make_shared<ps2::scene_source::WorldSkin>();
    program->skin=skin;
    for(unsigned i=0;i<2;++i) {
        auto inverse=identity;inverse[3][0]=10.f*(i+1);
        skin->joints[i]={binding,0,inverse,{19,0}};
    }
    ps2::scene_source::WorldDraw draw;draw.animation=binding;draw.program=program;
    std::shared_ptr<const ps2::scene_source::SkinPalette> retained;
    {
        ps2::visual_state::SceneSampleScope output;
        const auto a=ps2::visual_state::evaluate(draw,time);
        near(a.model[3][0],1,"model did not acquire its initial owner publication");
        near((*a.skin)[0][3][0],11,"a mid-draw publication split the model and skin pose");
        near((*a.skin)[1][3][0],21,"skin entries acquired different owner publications");
        auto second_part=draw;
        second_part.animation=std::make_shared<SkeletonBinding>(channel,first);
        const auto observed=ps2::visual_state::evaluate(second_part,time);
        near(observed.model[3][0],1,"parts of one output acquired different poses from the same skeleton");
        retained=a.skin;
        second_part.animation.reset();
        auto different_material=std::make_shared<ps2::scene_source::WorldModelState>(*program);
        different_material->color={1,0,0,1};
        second_part.program=different_material;
        for(unsigned i=0;i<32;++i) {
            auto part=ps2::visual_state::evaluate(second_part,time);
            if(part.skin!=retained)throw std::runtime_error("shared skin rebuilt for another mesh");
        }
        if(before->samples!=4)throw std::runtime_error("skin joints evaluated for each mesh");
        auto anchor=ps2::visual_state::evaluate(second_part,{19,0});
        if(anchor.skin.get()!=&skin->matrices)throw std::runtime_error("source anchor lost its exact skin");
    }
    const auto b=ps2::visual_state::evaluate(draw,time);
    near((*retained)[0][3][0],11,"a later source publication overwrote a retained palette");
    near(b.model[3][0],2,"same-time source coalescing retained a stale cached pose");
    near((*b.skin)[0][3][0],12,"same-time source coalescing retained a stale skin pose");
    near((*b.skin)[1][3][0],22,"repeated game time did not refresh the complete skin palette");
}
}
int main() {
    independent_coefficient_publication();concurrent_coefficient_readers();curves();cubic_publication_without_reader_join();sparse_visual_channel_ownership();
    arbitrary_rates();source_order();hierarchy();compound_procedural_rotation();parent_coefficients();partial_skin_palettes();simultaneous_scene_palettes();clip_events();reconstructed_hse_cells();visual_clip_transitions();irregular_clip_timing();early_publication();same_time_publications();
    std::cout<<checks<<" authored fractional animation checks passed\n";
}
