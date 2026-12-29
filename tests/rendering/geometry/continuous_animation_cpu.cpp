#include "skeleton_fixture.hpp"
#include "at1_cel_motion.hpp"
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
    if(!(std::abs(actual-expected)<=2e-5*std::max(1.,std::abs(expected)))) {
        std::cerr<<label<<": "<<actual<<" != "<<expected<<'\n';
        throw std::runtime_error(label);
    }
}
void cel_motion() {
    using namespace ps2::hse_motion;
    ps2::scene_source::CelMotion curve{};
    curve.start=10;curve.duration=120;
    near(curve.step(9),0,"cel anticipation");
    near(curve.step(70),12,"wrong visual midpoint");
    near(curve.step(155),24,"cel extrapolation");
    // Two differently coloured limbs move toward each other on a static
    // sheet. A camera pan, a hold or alpha blending cannot satisfy this.
    constexpr int w=48,h=48;
    constexpr unsigned top=0x800000ff,bottom=0x80ff0000;
    const std::uint32_t fine[]={top,bottom,top};
    auto scaled=Plane::sample(fine,3,ps2::scene_source::CelMotion::Cell{0,0,3,1},2,1);
    near(scaled.get(0,0)==top && scaled.paint({.45f,0},0,0)==bottom,1,"lost fine ink by double rounding");
    Plane a{w,h,std::vector<std::uint32_t>(w*h)},b=a;
    for(int y=0;y<12;++y)for(int x=0;x<12;++x) {
        a.ink[(y+4)*w+8+x]=b.ink[(y+4)*w+16+x]=top;
        a.ink[(y+30)*w+24+x]=b.ink[(y+30)*w+16+x]=bottom;
    }
    Pair field(a,b);
    auto image=a.ink;
    field.render(image,w,0,0,0);
    near(image==a.ink,1,"first cel changed");
    field.render(image,w,0,0,1);
    near(image==b.ink,1,"last cel changed");
    field.render(image,w,0,0,.5f);
    for(auto color:{top,bottom}) {
        int sum=0,count=0;
        for(int i=0;i<w*h;++i)if(image[i]==color){sum+=i%w;++count;}
        const auto expected=color==top ? 17.5f : 25.5f;
        near(count>100 && count<180 && std::abs(float(sum)/count-expected)<1.5f,1,"limb failed to traverse midpoint");
    }
    // Both boots occupy one silhouette at rest. The opening step must
    // expose two independent boots before reaching the wide drawing.
    a.ink.assign(w*h,0);b.ink=a.ink;
    for(int y=15;y<45;++y)for(int x=19;x<29;++x) {
        a.ink[y*w+x]=top;
        const int distance=std::max(0,y-30)*3/4;
        b.ink[y*w+x+(x<24 ? -distance : distance)]=x<24 ? top : bottom;
    }
    Pair walk(a,b);
    near(walk.last_stride.open && !walk.first_stride.open,1,"missing silhouette fork");
    auto glove=b;
    const auto &pose=walk.last_stride;
    const int wrist=pose.split-12;
    for(int x=wrist-1;x<=wrist+1;++x)glove.ink[(pose.fork-1)*w+x]=top;
    Stride overlap(glove,true);
    near(overlap.open && !overlap.legs(wrist,pose.fork-1),1,"glove rotates with the thigh");
    walk.render(image,w,0,0,.4f);
    for(auto color:{top,bottom}) {
        int count=0;
        for(int i=38*w;i<w*h;++i)if(image[i]==color)++count;
        near(count>6,1,"boot lost during stride");
    }
    Pair layers(a,b,false);
    near(layers.last_stride.open,0,"fitted legs to one battle layer");
    // At a half step, adjacent points must keep their order even where
    // a boot passes behind the cloth or a new hand covers the old one.
    const auto bounded=[](const Grid &g,float longitudinal,float shear) {
        for(int y=0;y<g.rows;++y)for(int x=0;x<g.cols;++x) {
            const auto v=g.at(x,y);
            const auto dx=g.at(x+1,y)-v,dy=g.at(x,y+1)-v;
            if(std::max(std::abs(dx.x),std::abs(dy.y))>longitudinal*Grid::pitch ||
               std::max(std::abs(dx.y),std::abs(dy.x))>shear*Grid::pitch)return false;
        }
        return true;
    };
    for(auto *g:{&walk.forward,&walk.back,&field.forward,&field.back})
        near(bounded(*g,.321f,.781f),1,"sprite motion folds at a silhouette edge");
    for(auto *g:{&layers.forward,&layers.back})
        near(bounded(*g,.161f,.281f),1,"battle layer changes shape too far");
    for(int step=1;step<24;++step) {
        walk.render(image,w,0,0,float(step)/24);
        for(auto c:image)if(c && c!=top && c!=bottom)near(0,1,"blended sprite ink");
        int count=0;
        for(int i=38*w;i<w*h;++i)count+=image[i]!=0;
        near(count>24,1,"both legs collapsed on a fast transition");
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
    ps2::scene_source::DeferredResult<Vector[]> cache[2];
    std::latch computing(1),resume(1);
    const Vector *graphics=nullptr;
    const auto build=[] {
        auto value=std::make_unique<Vector[]>(1);
        value[0]={1,2,3,4};
        return value;
    };
    std::thread render([&] {
        graphics=cache[0].acquire([&] {
            computing.count_down();
            resume.wait();
            return build();
        });
    });
    computing.wait();
    const auto *ee=cache[0].acquire(build);
    resume.count_down();
    render.join();
    if(ee!=graphics || ee[0]!=Vector{1,2,3,4})
        throw std::runtime_error("competing cubic readers did not retain the same immutable interval");
    const auto *reused=cache[0].acquire([]()->std::unique_ptr<Vector[]> {
        throw std::runtime_error("published interval rebuilt");
    });
    if(reused!=ee || cache[1].acquire(build)==ee)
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
    change.translation[0]+=11;change.scale[0]+=3;change.euler[2]=.5f;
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
    const auto old_contract=fixture_pose(topology,source,exact,identity,0,clock,end,
        nullptr,std::nullopt,previous,begin,channels.clip_sample);
    const auto new_contract=fixture_pose(topology,source,exact,identity,0,clock,end,
        nullptr,std::nullopt,previous,begin,{},std::move(sparse));

    // The queued immutable pose must survive the next Anime callback.
    for(auto joint=channels.first_edit;joint!=~0u;joint=channels.rows[joint].next_edit)
        channels.apply_animation(joint,*clip);
    channels.first_edit=~0u;channels.clip_sample_revision=channels.revision;
    if(channels.visual_ownership().size()!=0)
        throw std::runtime_error("next Anime callback left a stale visual owner");
    if(channels.rows[6].local.euler[2]!=.75f || channels.rows[17].local.euler[2]!=.5f ||
       channels.rows[17].local.translation!=channels.clip_sample[17].translation ||
       channels.rows[17].local.scale!=channels.clip_sample[17].scale)
        throw std::runtime_error("repeated Anime frame overwrote script edits or missed keyed channels");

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
    if(!new_contract->sample_cached(cache,50'000'000,count-1,world,normal) || cache.clocks_ready)
        throw std::runtime_error("source-owned joint prepared unused Anime clocks");
    if(!new_contract->sample_cached(cache,50'000'000,0,world,normal) || !cache.clocks_ready)
        throw std::runtime_error("selected animated joint lost its Anime clocks");
    if(!new_contract->sample_cached(cache,60'000'000,17,world,normal) || cache.clocks_ready)
        throw std::runtime_error("new source-owned sample reused the previous clock preparation");
    for(const std::int64_t time:{0,25'000'000,50'000'000,100'000'000,150'000'000}) {
        for(const auto joint:{0u,6u,17u,count-1}) {
            Matrix expected_world{},expected_normal{};
            if(!old_contract->sample(time,joint,expected_world,expected_normal) ||
               !new_contract->sample(time,joint,world,normal) ||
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
    const auto pose=fixture_pose(order,local,exact,identity,512,clock,{1,500'000'000});
    Matrix world{},normal{};
    for(double rate:{70.,117.,144.,165.,170.}) {
        for(unsigned sample=0;sample<60;++sample) {
            const auto ns=std::int64_t(sample*1.e9/rate);
            if(!pose->sample(ns,0,world,normal))throw std::runtime_error("lost visual skeleton joint");
            const auto angle=pi*double(ns)/1.e9;
            near(world[3][0],1+std::cos(angle),"hierarchy follows rotation around the author pivot");
            near(world[3][1],std::sin(angle),"child follows curved skeletal motion");
            near(std::hypot(world[3][0]-1.f,world[3][1]),1,"bone length is independent of output rate");
        }
    }
    if(!pose->sample(500'000'000,0,world,normal) || world!=exact[0].world || normal!=exact[0].normal)
        throw std::runtime_error("source pose is not bit-exact");
    if(pose->sample(500'000'000,9,world,normal))throw std::runtime_error("invalid joint accepted");
    clock.rate=0.;
    const auto paused=fixture_pose(order,local,exact,identity,512,clock,{1,500'000'000});
    if(!paused->sample(9'000'000'000,0,world,normal))throw std::runtime_error("expected source pose unavailable");
    if(world!=exact[0].world)throw std::runtime_error("paused source clock advanced on render");
    clock.rate=60.;clock.start_ns=500'000'000;
    const auto seek=fixture_pose(order,local,exact,identity,512,clock,{2,500'000'000});
    if(!seek->sample(0,0,world,normal))throw std::runtime_error("expected source pose unavailable");
    if(world!=exact[0].world)throw std::runtime_error("seek evaluated before the new author origin");
    // Both the clip and local input outlive neither the publication nor the
    // renderer. A later source edit cannot change an already queued pose.
    local[0].translation[0]=100;
    if(!pose->sample(250'000'000,0,world,normal))throw std::runtime_error("expected source pose unavailable");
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
            const auto pose=fixture_pose(topology,to,
                std::vector<JointTransform>{last,child},identity,order,AnimationClock{},end,
                nullptr,std::nullopt,from,begin);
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

// Reuse a single reader across aliases, rewinds and replacements of either
// Euler key. The reference forms a new arc for every numerical observation.
void procedural_reader_edits() {
    constexpr ps2::scene_source::VisualTime begin{3,0},end{3,100};
    const auto topology=std::make_shared<const SkeletonTopology>(std::initializer_list<HierarchyJoint>{
        {0,~0u,{}},{128,~0u,{}}});
    SkeletonSample cache;
    std::vector<LocalJoint> from(129,initial()),to=from;
    from[0].euler={-.4f,.5f,-.2f,0};to[0].euler={.3f,.6f,.2f,0};
    from[128].euler={.1f,-.8f,.3f,0};to[128].euler={.2f,.4f,-.4f,0};
    for(unsigned edit=0;edit<5;++edit) {
        const auto order=edit ? 128u : 64u;
        if(edit==2)from[0].euler[1]=.9f;
        if(edit==3)to[0].euler[0]=-.7f;
        if(edit==4) {to[0].translation[1]+=5.f;to[0].scale[0]=2.f;}
        const auto pose=fixture_pose(topology,to,std::vector<JointTransform>(129),identity,
                                     order,{},end,nullptr,std::nullopt,from,begin);
        for(unsigned j:{0u,128u,0u})for(int time:{25,75,25}) {
            const auto t=ps2::visual_state::phase(begin,end,time);
            const auto a=ps2::scene_camera::detail::normalize(joint_orientation(from[j].euler,order));
            const auto b=ps2::scene_camera::detail::normalize(joint_orientation(to[j].euler,order));
            const auto q=ps2::visual_state::RotationArc(a,b).at(t);
            const auto basis=ps2::visual_state::basis_matrix(ps2::scene_camera::detail::basis(q));
            auto local=from[j];
            local.translation=ps2::visual_state::mix(from[j].translation,to[j].translation,t);
            local.scale=ps2::visual_state::mix(from[j].scale,to[j].scale,t);
            const auto expected=compose_joint(local,{},identity,identity,order,&basis);
            Matrix world,normal;
            if(!pose->sample_cached(cache,time,j,world,normal) ||
               std::memcmp(&world,&expected.world,sizeof world) || std::memcmp(&normal,&expected.normal,sizeof normal))
                throw std::runtime_error("procedural Euler cache changed a sampled joint");
            ++checks;
        }
    }
}

void procedural_axis_and_held_child() {
    constexpr float pi=std::numbers::pi_v<float>;
    constexpr ps2::scene_source::VisualTime begin{3,0},end{3,100};
    const auto topology=std::make_shared<const SkeletonTopology>(std::initializer_list<HierarchyJoint>{
        {0,~0u,{1,2,-1,1}},{1,0,{.5f,-2,1,1}}});
    SkeletonSample cache;
    for(unsigned order:{64u,128u,256u,512u,1024u,2048u})for(unsigned axis=0;axis<3;++axis) {
        std::vector<LocalJoint> from(2,initial());
        from[0].translation[1]=-0.f;
        from[0].scale={.75f,1.5f,2.f,0};
        from[0].euler={.3f,-.2f,.4f,0};
        from[0].euler[axis]=axis==0 ? 3.f : 0.f;
        from[1].euler={-.1f,.4f,-.2f,0};
        auto to=from;
        to[0].translation[1]=0.f;
        to[0].euler[axis]=axis==0 ? -3.f : axis==1 ? pi : -.7f;
        const auto pose=fixture_pose(topology,to,std::vector<JointTransform>(2),identity,
                                     order,{},end,nullptr,std::nullopt,from,begin);
        for(int time:{25,75,25}) {
            const auto t=ps2::visual_state::phase(begin,end,time);
            auto local=from[0];
            // Wrap the first arc, keep the exact half-turn positive.
            const auto delta=axis==0 ? 2.f*pi-6.f : to[0].euler[axis];
            local.euler[axis]+=t*delta;
            const auto parent=compose_joint(local,topology->order[0].pivot,identity,identity,order);
            const auto child=compose_joint(from[1],topology->order[1].pivot,parent.world,parent.normal,order);
            Matrix world,normal;
            if(!pose->sample_cached(cache,time,1,world,normal) ||
               std::memcmp(&world,&child.world,sizeof world) || std::memcmp(&normal,&child.normal,sizeof normal))
                throw std::runtime_error("single-axis motion changed the held child's transform");
            ++checks;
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
    const auto pose=fixture_pose(topology,to,exact,identity,0,{}, {1,8},
                            nullptr,std::nullopt,from,{1,0});
    Matrix world,normal;
    SkeletonSample cache;
    for(unsigned pass=0;pass<3;++pass) {
        // The time stays fixed when the root changes. Read the leaf before
        // its parent and ask for an already cached sibling again.
        auto root=identity;root[3][0]=float(pass)*9.f;
        pose->last_segment()->prepare(cache,4,root,{});
        auto expected=exact;
        for(const auto &node:topology->order) {
            auto local=from[node.ordinal];
            local.translation[0]+=float(node.ordinal+1)*4.f;
            const auto &parent=node.parent==~0u ? root : expected[node.parent].world;
            const auto &parent_normal=node.parent==~0u ? identity : expected[node.parent].normal;
            expected[node.ordinal]=compose_joint(local,node.pivot,parent,parent_normal,0);
        }
        for(unsigned j:{1u,4u,0u,3u,0u,2u,1u}) {
            if(!pose->last_segment()->sample(cache,j,world,normal) ||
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
    const auto timeline=fixture_pose(order,to,
        std::vector<JointTransform>(bones,{identity,identity}),root,0,AnimationClock{},last,nullptr,motion,from,first);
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
    std::shared_ptr<const VisualSkeletonTimeline> events;AnimationClock clock;
    auto root=identity;
    ps2::scene_source::VisualTime previous{7,0};
    const auto publish=[&](auto authored,Word frame,std::int64_t ns,bool external=false,std::uint64_t epoch=7) {
        const ps2::scene_source::VisualTime time{epoch,ns};
        auto parent=identity;parent[3][0]=float(double(ns)*10./tick);
        const ParentMotion motion{previous,time,root,parent};
        clock.publish(authored,frame,time,external);
        std::vector<LocalJoint> local{initial()};authored->sample(frame,local);
        auto exact=identity;exact[3][0]=parent[3][0]+local[0].translation[0];
        events=fixture_pose(order,local,
            std::vector<JointTransform>{{exact,identity}},parent,0,clock,time,events.get(),motion);
        root=parent;previous=time;
    };
    Matrix world{},normal{};
    const auto at=[&](std::int64_t ns,double x,const char *label) {
        if(!events->sample(ns,0,world,normal))throw std::runtime_error("clip event lost a valid joint");
        near(world[3][0],x,label);
    };
    publish(a,0,0);publish(a,1,tick);
    const std::weak_ptr<const VisualSkeletonPose> old_a=events->last_segment();
    publish(b,0,2*tick);
    auto retained=events;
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
    const auto paused=events;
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
    if(!paused->sample(3*tick+tick/2,0,world,normal))throw std::runtime_error("expected source pose unavailable");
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
    if(!retained->sample(tick+tick/2,0,world,normal))throw std::runtime_error("expected source pose unavailable");
    near(world[3][0],16.5,"retained animation changed after source event compaction");
    retained.reset();
    if(!old_a.expired())throw std::runtime_error("animation events retained data outside the supported history");
    publish(c,0,0,false,8);
    at(0,200,"new timeline reused a previous epoch's animation event");
}

void accent_policy() {
    namespace accent=ps2::motion_accent;
    auto wide=translation(Interpolation::linear);
    wide.times={0,8};wide.set_keys({{0,0,0,1},{8,0,0,1}});
    auto narrow=wide;narrow.joint=1;
    narrow.times={0,6};narrow.set_keys({{0,0,0,1},{6,0,0,1}});
    const AnimationClip ordered({wide,narrow},2);
    const auto downstream=ordered.probe_seams(13.99,14.01);
    near(ordered.continuous_probe(0,0,downstream) &&
         !ordered.continuous_probe(1,0,downstream),1,"ordered 8→6 clock hid a downstream wrap");
    const auto no_wrap=ordered.probe_seams(11.99,12.01);
    near(ordered.continuous_probe(1,0,no_wrap),1,"raw modulus invented a wrap after upstream reduction");
    const Vector zero{},gap{10,0,0,0},slow{.1f,0,0,0},fast{.5f,0,0,0},reverse{-.1f,0,0,0};
    near(accent::duration(gap,zero,zero,zero)==0,1,"held pose cut must remain authored");
    near(accent::duration(gap,slow,slow,zero)==accent::maximum_ns,1,"slow transition should get the longer window");
    near(accent::duration(gap,fast,fast,zero)<accent::duration(gap,slow,slow,zero),1,
         "fast action was stretched like a slow action");
    near(accent::duration(gap,slow,reverse,Vector{.2f,0,0,0})<=accent::reversal_ns,1,
         "reversal was smeared over the long window");
    near(accent::duration(zero,slow,reverse,Vector{.2f,0,0,0})==accent::reversal_ns,1,
         "equal pose with a derivative seam lost its short bridge");
    near(accent::duration(gap,Vector{.01f,0,0,0},zero,zero)==0,1,"large pose cut was inferred as motion");
    constexpr auto duration=20'000'000LL;
    const auto at=accent::weights(0,duration),end=accent::weights(duration,duration);
    near(at.pose,1,"residual does not meet its outgoing pose");near(at.velocity,0,"residual tangent offset at seam");
    near(end.pose,0,"residual did not expire");near(end.velocity,0,"expired tangent");
    near(accent::cel_phase(0,800,200),0,"authored HSE hold was shortened");
    near(accent::cel_phase(0,800,500),.5,"HSE accent did not pass the midpoint");
    near(accent::cel_phase(0,800,800),1,"HSE accent missed its endpoint");
    float last=0;
    for(int t=0;t<=800;++t) {
        const auto phase=accent::cel_phase(0,800,t);
        near(phase>=last && phase>=0 && phase<=1,1,"HSE spacing overshot or reversed");
        last=phase;
    }
}

void accent_clip_transitions() {
    constexpr auto tick=ps2::scene_source::nominal_tick_ns;
    const auto clip=[](float x,float dx,float angle,float scale,bool step=false,float turn=0.f) {
        auto position=translation(step ? Interpolation::step : Interpolation::linear);
        position.times={0,120};position.set_keys({{x,0,0,1},{x+120*dx,0,0,1}});
        auto rotation=translation(Interpolation::linear);
        rotation.group={false,true,false};rotation.times={0,120};
        rotation.set_keys({{0,0,angle,0},{0,0,angle+120*turn,0}});
        auto size=translation(Interpolation::linear);
        size.group={false,false,true};size.times={0,120};
        size.set_keys({{scale,scale,scale,0},{scale,scale,scale,0}});
        return std::make_shared<AnimationClip>(std::vector{position,rotation,size},1);
    };
    const auto a=clip(0,1,0,1),b=clip(5,1,1,2),held=clip(30,0,0,1),accent=clip(90,0,0,1),step=clip(150,1,0,1,true);
    auto topology=std::make_shared<const SkeletonTopology>(std::initializer_list<HierarchyJoint>{{0,~0u,{}}});
    AnimationClock clock;
    std::shared_ptr<const VisualSkeletonTimeline> publication;
    ps2::scene_source::VisualTime previous{51,0};
    const auto publish=[&](const auto &authored,Word frame,std::int64_t ns,bool cut=false,unsigned epoch=51) {
        const ps2::scene_source::VisualTime time{epoch,ns};
        const ParentMotion motion{previous,time,identity,identity};
        clock.publish(authored,frame,time,false);
        std::vector<LocalJoint> local{initial()};authored->sample(frame,local);
        const auto exact=compose_joint(local[0],{},identity,identity,0);
        auto shared=std::make_shared<const std::vector<LocalJoint>>(std::move(local));
        auto joints=std::make_shared<const ExactClipPose>(std::vector<JointTransform>{exact});
        publication=std::make_shared<const VisualSkeletonTimeline>(VisualSkeletonPose{
            topology,shared,joints,{},shared,previous,time,motion,clock,0,cut},publication.get(),true);
        previous=time;
    };
    const auto sample=[&](std::int64_t time,bool smooth,
                          ps2::visual_state::SceneHistory history=ps2::visual_state::SceneHistory::visual) {
        Matrix world{},normal{};
        {
            ps2::visual_state::SceneSampleScope original(nullptr,false,{}, {},time,ps2::visual_state::SceneHistory::authored);
            if(!publication->sample(time,0,world,normal))throw std::runtime_error("authored animation sample failed");
        }
        ps2::visual_state::SceneSampleScope scope(nullptr,false,{}, {},time,history,{},smooth);
        ps2::scene_source::WorldDraw draw;
        draw.animation=publication;
        auto program=std::make_shared<ps2::scene_source::WorldModelState>();
        auto skin=std::make_shared<ps2::scene_source::WorldSkin>();
        skin->matrices[0]=world;
        skin->joints[0]={publication,0,identity,{previous.epoch,time}};
        program->skin=skin;draw.program=program;
        return ps2::visual_state::evaluate(draw,{previous.epoch,time});
    };
    publish(a,0,0);publish(a,1,tick);publish(b,0,2*tick);
    const auto start=2*tick;
    const auto retained=publication;
    const auto raw=sample(start,false);
    near(raw.model[3][0],5,"disabled accent mode changed authored pose");
    near(sample(start,true,ps2::visual_state::SceneHistory::authored).model[3][0],5,
         "authored scope applied an accent bridge");
    const auto begin=sample(start,true);
    near(begin.model[3][0],2,"moving transition did not meet outgoing trajectory");
    {
        namespace v=ps2::visual_state;
        v::SceneSampleScope accented_scope(nullptr,false,{}, {},start,v::SceneHistory::visual,{},true);
        Matrix accented{},authored{},again{},normal{};
        auto reader=publication->make_reader();
        if(!reader || !reader->sample(start,0,accented,normal))throw std::runtime_error("accent cache probe failed");
        {
            // Same reader and nanosecond, different admission policy.
            v::SceneSampleScope exact_scope(nullptr,true,{}, {},start,v::SceneHistory::authored);
            if(!reader->sample(start,0,authored,normal))throw std::runtime_error("nested authored cache probe failed");
        }
        if(!reader->sample(start,0,again,normal))throw std::runtime_error("accent cache resume failed");
        near(accented[3][0],2,"accented observation was not sampled");
        near(authored[3][0],5,"nested physical observation borrowed an accented cached pose");
        if(accented!=again)throw std::runtime_error("authored observation poisoned resumed accent");
    }
    if(!begin.skin)throw std::runtime_error("skin did not receive corrected pose at authored time");
    near((*begin.skin)[0][3][0],2,"skinning disagreed with the visible moving pose");
    // The static rotation and scale changes are intentional pose accents;
    // smoothing translation must not inadvertently blend those channels.
    near(std::hypot(begin.model[0][0],begin.model[0][1]),2,"held scale cut was smeared");
    near(std::atan2(begin.model[0][1],begin.model[0][0]),1,"held rotation cut was smeared");
    publish(b,1,3*tick);publish(b,2,4*tick);publish(b,3,5*tick);
    const auto middle=start+tick;
    const auto bridged=sample(middle,true).model[3][0],original=sample(middle,false).model[3][0];
    near(bridged>2 && bridged<original,1,"moving accent did not converge toward incoming pose");
    const auto finish=start+ps2::motion_accent::maximum_ns;
    if(sample(finish,true).model!=sample(finish,false).model)
        throw std::runtime_error("expired accent did not return to exact authored trajectory");
    auto latest=publication;publication=retained;
    near(sample(start,true).model[3][0],2,"later publication rewrote an older bridge");
    publication=latest;
    publish(held,0,6*tick,true);publish(held,1,7*tick);publish(accent,0,8*tick);
    near(sample(8*tick,true).model[3][0],90,"two stationary poses must remain an authored cut");
    publish(step,0,9*tick);
    near(sample(9*tick,true).model[3][0],150,"step track was smoothed");
    // The usual one-tick lookahead must not discard the part of a bridge
    // still visible before its expiry inside the newly sealed interval.
    const auto turning=clip(0,1,0,1,false,.02f);
    const auto angle=[](const Matrix &m){return std::atan2(m[0][1],m[0][0]);};
    const auto check_tail=[&](float dx,std::int64_t duration) {
        const auto incoming=clip(8,dx,.16f,1,false,.02f*dx);
        const auto seam=previous.time_ns+3*tick;
        publish(turning,0,seam-2*tick,true);publish(turning,1,seam-tick);
        const Word last=(duration-1)/tick;
        for(Word i=0;i<=last;++i)publish(incoming,i,seam+i*tick);
        const auto inside=seam+(last*tick+duration)/2;
        const auto early=sample(inside,true).model,raw_pose=sample(inside,false).model;
        near(early[3][0]<raw_pose[3][0],1,"missing accent before interval closure");
        near(angle(early)<angle(raw_pose),1,"missing angular accent before interval closure");
        publish(incoming,last+1,seam+(last+1)*tick);
        const auto closed=sample(inside,true).model;
        near(closed[3][0],early[3][0],"closing tick truncated the active accent");
        near(angle(closed),angle(early),"closing tick truncated the joint rotation");
        if(sample(seam+duration,true).model!=sample(seam+duration,false).model)
            throw std::runtime_error("accent survived its expiry inside a source tick");
    };
    check_tail(-1,ps2::motion_accent::reversal_ns);
    check_tail(1,ps2::motion_accent::maximum_ns);
    publish(b,0,0,true,52);
    near(sample(0,true).model[3][0],5,"new epoch inherited old accent");
    publish(a,119,0,true,53);
    publish(b,0,tick,false,53);
    near(sample(tick,true).model[3][0],5,"outgoing modulo wrap was mistaken for velocity");
    // A replacement in the same authored turn must not revive a transition
    // after a hard cut. A new clip in a new turn may still opt in normally.
    publish(a,0,2*tick,true,53);publish(b,0,2*tick,false,53);
    near(sample(2*tick,true).model[3][0],5,"same-time replacement revived a hard cut");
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
    std::shared_ptr<const VisualSkeletonTimeline> events;
    AnimationClock clock;
    ps2::scene_source::VisualTime previous{41,0};
    auto root=identity;
    const auto publish=[&](Word frame,std::int64_t ns) {
        const ps2::scene_source::VisualTime time{41,ns};
        auto parent=identity;parent[3][0]=float(double(ns)/1.e7);
        const ParentMotion motion{previous,time,root,parent};
        clock.publish(clip,frame,time,false);
        std::vector<LocalJoint> local{initial()};clip->sample(frame,local);
        auto exact=identity;exact[3][0]=parent[3][0]+local[0].translation[0];
        events=fixture_pose(order,local,
            std::vector<JointTransform>{{exact,identity}},parent,0,clock,time,events.get(),motion);
        previous=time;root=parent;
    };
    const auto check=[&](std::int64_t ns,double cursor) {
        ps2::scene_source::WorldDraw draw;
        draw.animation=events;draw.animation_joint=0;
        auto program=std::make_shared<ps2::scene_source::WorldModelState>();
        auto skin=std::make_shared<ps2::scene_source::WorldSkin>();
        skin->joints[0]={events,0,identity,{41,-1}};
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
    std::shared_ptr<const VisualSkeletonTimeline> events;AnimationClock clock;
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
        events=fixture_pose(order,std::vector{local},
            std::vector<JointTransform>{{exact,identity}},root,0,clock,time,events.get(),motion,
            std::vector{old_local},previous);
        const auto publication=events;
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
    if(!retained->sample(tick/2,0,world,normal))throw std::runtime_error("expected source pose unavailable");
    near(world[3][0],double(tick/2)*130./1.e9,
         "a producer stall replaced the retained image's earlier immutable animation");
    channel->publish(std::make_shared<const SkeletonPublication>(SkeletonPublication{
        {12,0},channel->lease()->pose}));
    if(!retained->sample(tick/3,0,world,normal))throw std::runtime_error("expected source pose unavailable");
    near(world[3][0],double(tick/3)*130./1.e9,
         "a new epoch replaced an already retained skeleton binding");
}

void coalesced_skin_anchor() {
    using namespace ps2::scene_source;
    constexpr VisualTime time{53,10'000'000};
    const auto order=std::make_shared<const SkeletonTopology>(
        std::initializer_list<HierarchyJoint>{{0,~0u,{}}});
    std::shared_ptr<const VisualSkeletonTimeline> events;
    auto channel=std::make_shared<SkeletonChannel>();
    const auto publish=[&](float x) {
        auto local=initial();local.translation[0]=x;
        const auto row=compose_joint(local,{},identity,identity,0);
        events=fixture_pose(order,std::vector{local},
            std::vector{row},identity,0,AnimationClock{},time,events.get());
        auto publication=std::make_shared<SkeletonPublication>(SkeletonPublication{time,events});
        channel->publish(publication);
        return publication;
    };
    auto binding=std::make_shared<SkeletonBinding>(channel,publish(1.f));
    WorldDraw draw;
    draw.animation=binding;
    auto program=std::make_shared<WorldModelState>();
    auto skin=std::make_shared<WorldSkin>();
    draw.program=program;program->skin=skin;
    auto inverse=identity;inverse[3][0]=.1f;
    skin->joints[2]={binding,0,inverse,time};
    auto first_world=identity;first_world[3]=initial().translation;first_world[3][0]=1.f;
    skin->matrices[2]=ps2::vu_math::multiply(first_world,inverse);
    skin->matrices[3]=identity;
    std::shared_ptr<const SkinPalette> held;
    {
        ps2::visual_state::SceneSampleScope output;
        const auto before=ps2::visual_state::evaluate(draw,time);
        held=before.skin;
        if(held.get()!=&skin->matrices)throw std::runtime_error("unchanged skin lost its source anchor");
        publish(5.25f);
        const auto pinned=ps2::visual_state::evaluate(draw,time);
        if(pinned.model!=before.model || pinned.skin!=held)
            throw std::runtime_error("same-time replacement split an in-flight model and palette");
    }
    const auto after=ps2::visual_state::evaluate(draw,time);
    near(after.model[3][0],5.25,"retained draw missed the coalesced model");
    auto expected=skin->matrices;
    expected[2]=ps2::vu_math::multiply(after.model,inverse);
    if(!after.skin || *after.skin!=expected || *held!=skin->matrices)
        throw std::runtime_error("coalesced model and anchored skin used different joint publications");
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
    cel_motion();
    std::cout<<"animation transitions "<<(ps2::visual_state::animation_transitions_enabled() ? "on" : "off")<<'\n';
    independent_coefficient_publication();concurrent_coefficient_readers();curves();cubic_publication_without_reader_join();sparse_visual_channel_ownership();
    arbitrary_rates();source_order();hierarchy();compound_procedural_rotation();procedural_reader_edits();procedural_axis_and_held_child();parent_coefficients();partial_skin_palettes();simultaneous_scene_palettes();clip_events();accent_policy();accent_clip_transitions();irregular_clip_timing();early_publication();coalesced_skin_anchor();same_time_publications();
    std::cout<<checks<<" authored fractional animation checks passed\n";
}
