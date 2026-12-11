// Repeated consumers of the production World sampler. No GPU is executed.
// compare_visual_observation.py builds this same workload against both trees.
#include "render/gpu/scene/visual.hpp"
#include <chrono>
#include <cstdio>
#include <ctime>
#include <string>

using namespace ps2;
using namespace scene_source;
using namespace renderer::gpu::hw::live;

template<class Scene>
auto consume(typename Scene::WorldPose &scratch,const typename Scene::World &world,
             std::int64_t time,bool probe) {
    if constexpr(requires {Scene::sample_world(scratch,world,*world.object,time,false,probe);})
        return Scene::sample_world(scratch,world,*world.object,time,false,probe);
    else return Scene::sample_world(scratch,world,*world.object,time);
}

int main(int argc,char **argv) try {
    if(argc!=5)throw std::runtime_error("expected objects, warmup, outputs, traversals");
    const unsigned count=std::stoul(argv[1]),warmup=std::stoul(argv[2]),
        outputs=std::stoul(argv[3]),traversals=std::stoul(argv[4]);
    if(!count || count>16384 || warmup>1000 || !outputs || outputs>10000 || !traversals || traversals>4)
        throw std::runtime_error("invalid observation workload");
    constexpr auto tick=nominal_tick_ns;
    const Matrix identity=WorldDraw{}.model;
    std::vector<OwnedScene::World> worlds;
    worlds.reserve(count);
    for(unsigned i=0;i<count;++i) {
        auto node=std::make_shared<WorldInstance>();
        auto &draw=node->source.object;
        draw.instance=i+1;
        draw.space=WorldSpace::particle;
        draw.anchor={float(i),3,5,1};
        draw.billboard={identity[0],identity[1],identity[2]};
        draw.particle.extent_rotation={4,6,1,0};
        draw.source.camera.view=draw.source.camera.projection=identity;
        visual_state::ObjectOwner motion;
        motion.publish(draw,{1,0});
        const auto angle=.3f+float(i%7)*.03f;
        draw.model[0]={std::cos(angle),std::sin(angle),0,0};
        draw.model[1]={-std::sin(angle),std::cos(angle),0,0};
        draw.model[3][0]=float(i)+10.f;
        draw.anchor[0]+=8;
        draw.particle.translation={2,4,6,1};
        draw.particle.extent_rotation={6,8,std::cos(angle),std::sin(angle)};
        draw.fog=128.f;
        draw.visual=std::make_shared<const VisualWorldState>(VisualWorldState{
            {1,tick},motion.publish(draw,{1,tick}),{},{}});
        worlds.emplace_back(std::move(node));
    }
    const auto cpu=[] {
        timespec t{};
        if(clock_gettime(CLOCK_THREAD_CPUTIME_ID,&t))throw std::runtime_error("CPU clock");
        return std::uint64_t(t.tv_sec)*1'000'000'000u+std::uint64_t(t.tv_nsec);
    };
    std::uint64_t digest=0xcbf29ce484222325ull;
    visual_state::SceneSampler sampler;
    OwnedScene::WorldPose scratch;
    for(unsigned frame=0;frame<warmup+outputs;++frame) {
        const auto time=(frame%97+1)*tick/99;
        const auto used=cpu();
        const auto started=std::chrono::steady_clock::now();
        {
            visual_state::SceneSampleScope output(&sampler,true,{}, {},time);
            for(unsigned pass=0;pass<traversals;++pass)for(const auto &world:worlds) {
                const auto sample=consume<OwnedScene>(scratch,world,time,traversals>1 && !pass);
                for(float value:{sample.pose.model[0][0],sample.pose.model[3][0],sample.pose.anchor[0],
                                  sample.pose.particle.extent_rotation[2],sample.pose.fog})
                    digest=(digest^std::bit_cast<std::uint32_t>(value))*0x100000001b3ull;
            }
        }
        const auto elapsed=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-started).count();
        if(frame>=warmup)std::printf("sample %.3f %.3f\n",double(cpu()-used)/1000.,elapsed);
    }
    std::printf("hash %016llx\n",static_cast<unsigned long long>(digest));
    return 0;
} catch(const std::exception &error) {std::fprintf(stderr,"%s\n",error.what());return 1;}
