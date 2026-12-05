// Linux CPU A/B fixture; see compare_animation_lifecycle.py.
#include "at1_hip_game_pose.hpp"
#include "at1_scene_capture.hpp"
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <string_view>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
std::uint32_t slow_ld32(std::uint32_t) { std::abort(); }
std::uint16_t slow_ld16(std::uint32_t) { std::abort(); }
std::uint64_t cycles{};
std::uint64_t now() { return cycles; }
}

namespace {
using namespace ps2;
using namespace ps2::hip_pose;
constexpr unsigned joint_count=96, skeleton_count=12;
constexpr auto period=scene_source::nominal_tick_ns;
std::uint64_t digest=14695981039346656037ull;
std::uint64_t tick{};

double cpu_us() {
    timespec time{};
    if(clock_gettime(CLOCK_THREAD_CPUTIME_ID,&time))throw std::runtime_error("CPU clock");
    return double(time.tv_sec)*1.e6+double(time.tv_nsec)*.001;
}
void hash_vector(const Vector &vector) {
    for(float value:vector)digest=(digest^std::bit_cast<unsigned>(value))*1099511628211ull;
}
void hash_matrix(const Matrix &matrix) {
    for(const auto &column:matrix)hash_vector(column);
}
void sample_time(bool transition,double started) {
    std::printf("%s %.3f\n",transition ? "transition" : "steady",cpu_us()-started);
}

// Build the same authored keys against either revision's clip importer.
template<class T> void set_controls(T &track,std::vector<Vector> values) {
    if constexpr(requires {track.set_keys(std::move(values));})track.set_keys(std::move(values));
    else track.keys=std::move(values);
}
template<class T> auto clip_from(std::vector<Track> tracks) {
    if constexpr(std::is_constructible_v<T,std::vector<Track>,unsigned>)
        return std::make_shared<T>(std::move(tracks),joint_count);
    else {
        auto clip=std::make_shared<T>();
        clip->tracks=std::move(tracks);
        for(unsigned i=0;i<joint_count;++i)clip->destinations.push_back(i);
        return clip;
    }
}
auto authored_clip(unsigned actor,std::string_view mode) {
    std::vector<Track> tracks;
    for(unsigned joint=0;joint<joint_count;++joint) {
        Track track;
        const bool linear=mode=="linear" || (mode=="mixed" && joint%4);
        track.interpolation=linear ? Interpolation::linear : Interpolation::bezier;
        track.joint=joint;
        track.group={true,true,true};
        track.ordered=true;
        std::vector<Vector> values;
        for(unsigned key=0;key<9;++key) {
            track.times.push_back(key*8);
            for(unsigned c=0;c<(linear ? 3u : 9u);++c) {
                const float value=float((actor+joint+c+key)%13)*.0131f;
                values.push_back({value,value+1.1f,value-2.2f,value+.211f});
            }
        }
        set_controls(track,std::move(values));
        tracks.push_back(std::move(track));
    }
    return clip_from<AnimationClip>(std::move(tracks));
}
void skeletons(std::string_view mode) {
    auto start=cpu_us();
    std::array<std::shared_ptr<const AnimationClip>,skeleton_count> clips;
    std::array<std::vector<LocalJoint>,skeleton_count> previous;
    std::vector<HierarchyJoint> joints;
    for(unsigned i=0;i<joint_count;++i)joints.push_back({i,i ? (i-1)/2 : ~0u,{}});
    auto order=std::make_shared<const SkeletonTopology>(std::move(joints));
    for(unsigned actor=0;actor<skeleton_count;++actor) {
        clips[actor]=authored_clip(actor,mode);
        previous[actor].resize(joint_count,LocalJoint{{1,2,3,1},{0,0,0,0},{1,1,1,0}});
    }
    for(unsigned step=0;step<40;++step) {
        const scene_source::VisualTime time{1,(step+1)*period},before{1,step*period};
        for(unsigned actor=0;actor<skeleton_count;++actor) {
            auto local=previous[actor];
            clips[actor]->sample(step+1,local);
            std::vector<JointTransform> exact(joint_count);
            for(const auto &node:order->order) {
                const auto &world=node.parent==~0u ? identity : exact[node.parent].world;
                const auto &normal=node.parent==~0u ? identity : exact[node.parent].normal;
                exact[node.ordinal]=compose_joint(local[node.ordinal],node.pivot,world,normal,0);
            }
            AnimationClock clock{clips[actor],time,0,step+1,60.};
            VisualSkeletonPose pose(order,local,exact,identity,0,clock,time,std::nullopt,previous[actor],before);
            // Four visual samples between successive EE poses, four skin bindings per model.
            for(unsigned frame=1;frame<=4;++frame)for(unsigned binding=0;binding<4;++binding) {
                Matrix world,normal;
                if(!pose.sample(before.time_ns+frame*period/5,joint_count-1-binding,world,normal))
                    throw std::runtime_error("missing joint");
                hash_matrix(world);
                hash_matrix(normal);
            }
            previous[actor]=std::move(local);
        }
        if(step==39) {clips={};previous={};order.reset();}
        sample_time(!step,start);
        start=cpu_us();
    }
}
void store_float(unsigned address,float value) { std::memcpy(g_ram+address,&value,sizeof(value)); }
void field_actors() {
    namespace capture=at1_scene_capture;
    namespace scene=capture::actor_scene;
    auto start=cpu_us();
    capture::configure(false,[] {return tick;});
    for(tick=1;tick<=100;++tick) {
        const bool transition=tick==1 || tick%10==0;
        if(transition)capture::reset_actor_scene();
        cycles=tick*(kEeClock/60);
        const auto time=scene_source::source_time_ns(cycles,kEeClock)-4'000'000;
        for(unsigned slot=0;slot<16;++slot) {
            const unsigned address=0x1500000+slot*512;
            if(transition) {
                at1_scene_registry::source_register(at1_scene_registry::original_base+slot*4,address);
                store_float(address+64+144,1.f);
            }
            store_float(address+96,float(slot*3+tick));
            store_float(address+64+140,tick%12==4 ? 2.f : 1.f);
            Cpu cpu{};cpu.r[16].w[0]=address;
            scene::simulation_updated(cpu);
            auto &actor=scene::actors[slot];
            scene::Parameters values;
            values.sprites=true;values.sx=values.sy=std::bit_cast<unsigned>(1.f);
            values.pose_x=int(slot*10);values.pose_y=int(slot*3);
            for(unsigned part=0;part<6;++part) {
                if(transition) {
                    at1_actor_projection::SourcePart source{};
                    source.x_scale=source.y_scale=4096;
                    source.width=8+part;source.height=12;source.u=part*10;
                    if((part+slot)%5==0)values.pose_x+=int(tick%7);
                    if(!scene::prepare_part(actor,part,source,values,1))
                        throw std::runtime_error("missing part");
                }
                auto draw=actor.parts[part].draw;
                visual_state::evaluate_into(draw,{1,time});
                hash_vector(draw.source.anchor);
                hash_matrix(draw.model);
                digest^=draw.instance;
            }
        }
        if(tick==100)capture::configure(false);
        sample_time(transition,start);
        start=cpu_us();
    }
}
}
int main(int argc,char **argv) {
    if(argc!=2)return 2;
    const std::string_view workload=argv[1];
    if(workload=="actors")field_actors();
    else if(workload=="bezier" || workload=="mixed" || workload=="linear")skeletons(workload);
    else return 2;
    std::printf("hash %016llx\n",static_cast<unsigned long long>(digest));
}
