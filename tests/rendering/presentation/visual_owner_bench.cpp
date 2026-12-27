// Build with -O2 -std=c++20 -ffp-contract=off and -Iupstream/runtime/runtime/include.
// Each source particle has a motion owner plus an independently projected fog channel,
// as in battle_particle_ingress.cpp and VisualOwners::publish.
#include "at1_visual_state.hpp"
#include <chrono>
#include <cstdio>
#include <ctime>
#include <string>

using namespace ps2;
using namespace scene_source;
using namespace visual_state;

namespace {
auto cpu_ns() {
    timespec time{};
    if(clock_gettime(CLOCK_THREAD_CPUTIME_ID,&time))throw std::runtime_error("thread CPU clock");
    return std::int64_t(time.tv_sec)*1'000'000'000+time.tv_nsec;
}
struct Owner {
    ObjectOwner motion,fog;
    WorldDraw draw;
    std::shared_ptr<const ObjectCurve> path,attenuation;
};
template<class Work>
void measure(const char *phase,unsigned sample,bool timed,Work work) {
    const auto cpu=cpu_ns();
    const auto begin=std::chrono::steady_clock::now();
    work();
    const auto end=std::chrono::steady_clock::now();
    const auto used=cpu_ns()-cpu;
    if(timed)std::printf("OWNER phase=%s sample=%u wall_us=%.3f cpu_us=%.3f\n",phase,sample,
        std::chrono::duration<double,std::micro>(end-begin).count(),double(used)/1000.);
}
}
int main(int argc,char **argv) try {
    if(argc!=4)throw std::runtime_error("arguments: object count, warmup ticks, sample ticks");
    const unsigned count=std::stoul(argv[1]),warmup=std::stoul(argv[2]),samples=std::stoul(argv[3]);
    if(!count || count>16384 || warmup<2 || warmup>1000 || !samples || samples>10000)
        throw std::runtime_error("invalid owner benchmark size");
    std::vector<Owner> owners(count);
    const Matrix identity=WorldDraw{}.model;
    for(unsigned i=0;i<count;++i) {
        auto &draw=owners[i].draw;
        draw.instance=i+1;
        draw.space=WorldSpace::particle;
        draw.billboard={identity[0],identity[1],identity[2]};
        draw.particle.camera_transform=identity;
        draw.particle.extent_rotation={8.f,6.f,1.f,0.f};
    }
    std::size_t new_fog=0,new_motion=0;
    for(unsigned tick=0;tick<warmup+samples;++tick) {
        const VisualTime time{1,std::int64_t(tick)*nominal_tick_ns};
        for(unsigned i=0;i<count;++i) {
            auto &draw=owners[i].draw;
            draw.particle.translation[0]=float(tick+i);
            // A subset changes projected fog each tick. All particles move.
            draw.fog=float(((tick+i)/8)%256);
        }
        const auto timed=tick>=warmup;
        measure("motion-publication",tick,timed,[&] {
            for(auto &entry:owners) {
                const auto &curve=entry.motion.publish(entry.draw,time,false,tick+1,ObjectCurve::all&~ObjectCurve::fog);
                new_motion+=timed && curve!=entry.path;
                entry.path=curve;
            }
        });
        measure("fog-publication",tick,timed,[&] {
            for(auto &entry:owners) {
                const auto &curve=entry.fog.publish(entry.draw,time,false,tick+1,ObjectCurve::fog);
                new_fog+=timed && curve!=entry.attenuation;
                entry.attenuation=curve;
            }
        });
        const auto when=time.time_ns-nominal_tick_ns/2;
        measure("sample",tick,timed,[&] {
            for(auto &entry:owners) {
                entry.path->sample(entry.draw,when);
                entry.attenuation->sample(entry.draw,when);
            }
        });
        if(tick)for(unsigned i=0;i<count;++i) {
            const float expected=(float(((tick-1+i)/8)%256)+float(((tick+i)/8)%256))*.5f;
            if(!(std::abs(owners[i].draw.particle.translation[0]-(tick+i-.5f))<=.0001f) ||
               !(std::abs(owners[i].draw.fog-expected)<=.0001f))
                throw std::runtime_error("invalid sampled particle position or fog");
        }
    }
    std::printf("OWNER_ACCEPT objects=%u samples=%u new_motion=%zu new_fog=%zu\n",count,samples,new_motion,new_fog);
    return 0;
} catch(const std::exception &error) {std::fprintf(stderr,"%s\n",error.what());return 1;}
