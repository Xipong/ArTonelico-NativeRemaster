// Builds with the same flags and include paths as continuous_animation_cpu.cpp.
// Each visual sample reads one model transform and four palette joints per actor.
#include "skeleton_fixture.hpp"
#include <chrono>
#include <cstdio>
#include <ctime>
#include <string>
using namespace ps2::hip_pose;

int main(int argc,char **argv) try {
    if(argc<6 || argc>8)throw std::runtime_error("arguments: skeletons, joints, warmup, samples, referenced joints, [xyz] [readers|distinct|unique]");
    bool xyz=false;
    enum class Input { shared,readers,distinct,unique };
    auto input=Input::shared;
    for(int i=6;i<argc;++i) {
        const std::string option(argv[i]);
        if(option=="xyz" && !xyz)xyz=true;
        else if(input!=Input::shared)throw std::runtime_error("conflicting input modes");
        else if(option=="readers")input=Input::readers;
        else if(option=="distinct")input=Input::distinct;
        else if(option=="unique")input=Input::unique;
        else throw std::runtime_error("expected xyz, readers, distinct or unique");
    }
    const bool independent=input!=Input::shared,distinct=input==Input::distinct || input==Input::unique;
    const unsigned actors=std::stoul(argv[1]),bones=std::stoul(argv[2]),
        warmup=std::stoul(argv[3]),samples=std::stoul(argv[4]),bindings=std::stoul(argv[5]);
    if(!bindings || bindings>bones || !actors || actors>1024 || bones<5 || bones>1024 || warmup>1000 || !samples || samples>10000)
        throw std::runtime_error("invalid skeletal workload");
    std::vector<HierarchyJoint> nodes;
    std::vector<LocalJoint> start(bones,LocalJoint{{1,2,3,1},{0,0,0,0},{1,1,1,0}});
    for(unsigned i=0;i<bones;++i)nodes.push_back({i,i ? (i-1)/2 : ~0u,{}});
    const auto order=std::make_shared<const SkeletonTopology>(std::move(nodes));
    const auto cpu=[] {
        timespec t{};if(clock_gettime(CLOCK_THREAD_CPUTIME_ID,&t))throw std::runtime_error("CPU clock");
        return std::int64_t(t.tv_sec)*1'000'000'000+t.tv_nsec;
    };
    constexpr std::int64_t period=ps2::scene_source::nominal_tick_ns;
    constexpr ps2::scene_source::VisualTime from{1,0},to{1,period};
    for(const unsigned moving:{0u,1u,4u}) {
        auto end=start;
        for(unsigned i=0;i<bones;++i)if(moving && i%moving==0) {
            for(unsigned axis=xyz ? 0u : 2u;axis<3;++axis) {
                start[i].euler[axis]=float(i%7+axis)*.1f;end[i].euler[axis]=start[i].euler[axis]+.1f;
            }
        } else start[i].euler=end[i].euler={};
        std::vector<JointTransform> exact(bones);
        std::vector<std::shared_ptr<const VisualSkeletonTimeline>> skeletons;
        for(unsigned i=0;i<actors;++i) {
            auto a=start,b=end;
            if(distinct && moving) {
                for(unsigned j=0;j<bones;j+=moving)
                    for(unsigned axis=xyz ? 0u : 2u;axis<3;++axis) {
                        a[j].euler[axis]+=float(i)*.005f;
                        b[j].euler[axis]+=float(i)*.006f;
                        if(input==Input::unique) {
                            // Break the fixture's seven-joint cycle as well.
                            a[j].euler[axis]+=float(j)*.00037f;
                            b[j].euler[axis]+=float(j)*.00019f;
                        }
                    }
            }
            if(!i || (distinct && moving))for(const auto &node:order->order) {
                const auto &parent=node.parent==~0u ? identity : exact[node.parent].world;
                const auto &normal=node.parent==~0u ? identity : exact[node.parent].normal;
                exact[node.ordinal]=compose_joint(b[node.ordinal],node.pivot,parent,normal,0);
            }
            skeletons.push_back(fixture_pose(order,b,exact,identity,0,AnimationClock{},to,nullptr,std::nullopt,a,from));
        }
        // The standalone sampler shares scratch between identical actors.
        // A renderer instead creates a separate reader for each publication.
        std::vector<std::unique_ptr<ps2::scene_source::WorldAnimation::Reader>> readers;
        if(independent)for(const auto &pose:skeletons)readers.push_back(pose->make_reader());
        for(unsigned i=0;i<warmup+samples;++i) {
            const auto ns=moving ? std::int64_t(i+1)*period/(samples+warmup+1) : period+i+1;
            const auto begin_cpu=cpu();const auto begin=std::chrono::steady_clock::now();
            float checksum=0;
            const auto sample=[&](const auto &sources) {
                for(const auto &pose:sources)for(unsigned binding=0;binding<bindings;++binding) {
                    Matrix world,normal;
                    if(!pose->sample(ns,bones-1-binding,world,normal))throw std::runtime_error("missing joint");
                    checksum+=world[3][1]+normal[0][0];
                }
            };
            if(independent)sample(readers);
            else sample(skeletons);
            const auto elapsed=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-begin).count();
            const auto used=double(cpu()-begin_cpu)/1000.;
            if(i>=warmup)std::printf("SKELETON moving_every=%u sample=%u wall_us=%.3f cpu_us=%.3f checksum=%.7g\n",
                moving,i-warmup,elapsed,used,checksum);
        }
    }
    return 0;
} catch(const std::exception &e) { std::fprintf(stderr,"%s\n",e.what());return 1; }
