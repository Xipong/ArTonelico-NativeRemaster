// CPU A/B for consecutive HiP meshes. Use the continuous_animation_cpu.cpp
// include paths and -ffp-contract=off. One part per joint tests independent
// models. Larger groups share a publication as in VisualOwners::publish_model.
#include "../geometry/skeleton_fixture.hpp"
#include <bit>
#include <chrono>
#include <cstdio>
#include <string>

namespace {
using namespace ps2;
using namespace scene_source;
using namespace hip_pose;
using Clock=std::chrono::steady_clock;
constexpr unsigned count=384,warmup=10,outputs=120;

std::uint64_t digest=14695981039346656037ull;
void hash_words(const auto &value) {
    for(auto word:std::bit_cast<std::array<std::uint32_t,sizeof(value)/4>>(value))
        digest=(digest^word)*1099511628211ull;
}

void run(bool animated,unsigned parts,unsigned phases) {
    const unsigned joints=count/parts;
    std::vector<HierarchyJoint> nodes;
    for(unsigned i=0;i<joints;++i)nodes.push_back({i,~0u,{}});
    const auto topology=std::make_shared<const SkeletonTopology>(std::move(nodes));
    std::vector<visual_state::PoseOwner<Matrix>> owners(joints);
    std::vector<WorldDraw> draws(count);
    std::vector<std::optional<WorldSample>> observed(count*phases);
    visual_state::CameraOwner camera;
    visual_state::SceneSampler sampler;
    const auto updates=std::make_shared<SkeletonChannel>();
    std::shared_ptr<const VisualSkeletonTimeline> timeline;
    std::vector<LocalJoint> previous;
    VisualTime before;
    for(unsigned tick=0;tick<=warmup+outputs;++tick) {
        const VisualTime end{1,tick*nominal_tick_ns};
        Camera view;
        view.identity=view.generation=1;view.sample=tick+1;view.time=end;
        view.axes={identity[0],identity[1],identity[2]};
        view.eye={float(tick)*.5f,1,2,1};view.bias_zoom={0,0,1,0};
        view.view=scene_camera::view_from_pose(view.axes,view.eye,view.bias_zoom);
        view.projection=identity;
        const auto &shot=camera.publish(view);
        std::vector<LocalJoint> local(joints);
        std::vector<JointTransform> exact(joints);
        for(unsigned i=0;i<joints;++i) {
            const auto theta=float(i)*.07f+float(tick)*.19f;
            local[i]={{float(i+tick),std::sin(theta)*4,float(i%7),1},{0,0,theta,0},{1,1,1,0}};
            exact[i]=compose_joint(local[i],{},identity,identity,0);
        }
        std::shared_ptr<const SkeletonBinding> animation;
        if(animated) {
            timeline=fixture_pose(topology,local,exact,identity,0,{},end,timeline.get(),{},previous,before);
            auto publication=std::make_shared<const SkeletonPublication>(SkeletonPublication{end,timeline});
            updates->publish(publication);
            animation=std::make_shared<const SkeletonBinding>(updates,publication);
        }
        for(unsigned i=0;i<joints;++i) {
            const auto &curve=owners[i].publish(exact[i].world,end,false,tick+1);
            const auto state=std::make_shared<const VisualWorldState>(VisualWorldState{
                end,curve,{},shot,camera.updates()});
            for(unsigned p=0;p<parts;++p) {
                auto &draw=draws[i*parts+p];
                draw.space=WorldSpace::world;draw.instance=i*parts+p+1;
                draw.model=exact[i].world;draw.visual=state;draw.source.camera=view;
                draw.animation=animation;draw.animation_joint=i;
            }
        }
        previous=std::move(local);before=end;
        if(!tick)continue;
        // Include the first fractional read, per-output observation and all
        // meshes. Exclude source generation, publication and verification.
        const auto start=Clock::now();
        for(unsigned frame=0;frame<phases;++frame) {
            const auto when=end.time_ns-nominal_tick_ns+(2*frame+1)*nominal_tick_ns/(2*phases);
            visual_state::SceneSampleScope output(&sampler,true,{}, {},when);
            for(unsigned i=0;i<count;++i) {
                const auto &draw=draws[i];
                auto &sample=observed[count*frame+i].emplace(draw,draw.source.camera);
                visual_state::evaluate_into(sample,draw,{0,when});
            }
        }
        const auto elapsed=std::chrono::duration<double,std::micro>(Clock::now()-start).count();
        if(tick>warmup)std::printf("sample %.3f\n",elapsed);
        for(unsigned i=0;i<observed.size();++i) {
            const auto &row=*observed[i];
            const auto x=float(tick-1)+(float(i/count)+.5f)/phases;
            if(bool(row.normal)!=animated || row.skin ||
               !(std::abs(row.model[3][0]-(float(i%count/parts)+x))<.0001f) ||
               !(std::abs(row.camera.eye[0]-.5f*x)<.0001f))
                throw std::runtime_error("invalid joint or camera sample");
            hash_words(static_cast<const WorldPose &>(row));
            hash_words(row.camera);
            if(row.normal)hash_words(*row.normal);
        }
    }
    std::printf("hash %016llx\n",static_cast<unsigned long long>(digest));
}
}

int main(int argc,char **argv) try {
    if(argc!=4)throw std::runtime_error("expected rigid|animated, meshes per joint and phases");
    const std::string mode(argv[1]);
    const auto parts=std::stoul(argv[2]),phases=std::stoul(argv[3]);
    if((mode!="rigid" && mode!="animated") || !parts || count%parts || !phases || phases>8)
        throw std::runtime_error("use rigid|animated, a divisor of 384 and 1..8 phases");
    run(mode=="animated",parts,phases);
    return 0;
} catch(const std::exception &error) {std::fprintf(stderr,"%s\n",error.what());return 1;}
