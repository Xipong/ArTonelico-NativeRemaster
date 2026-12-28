// Sample newly published motion every EE tick. Pass the number of fractional
// observations per interval and the motion: move, turn, spin, both or static.
// See docs/rendering/presentation/presentation-timing.md for the CPU A/B.
#include "at1_visual_state.hpp"
#include <bit>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <string>
#ifdef AT1_COUNT_INTERVAL_ARCS
// Count the production libm calls separately from the timing build.
static unsigned rotations,headings;
extern "C" double __real_acos(double);
extern "C" float __real_atan2f(float,float);
extern "C" double __wrap_acos(double a) {++rotations;return __real_acos(a);}
extern "C" float __wrap_atan2f(float a,float b) {++headings;return __real_atan2f(a,b);}
#endif

using namespace ps2;
using namespace ps2::scene_source;
using namespace ps2::visual_state;
namespace {
double now_us() {
#ifdef _WIN32
    // Windows thread accounting can round a whole sample to zero.
    using namespace std::chrono;
    return duration<double,std::micro>(steady_clock::now().time_since_epoch()).count();
#else
    timespec time{};
    if(clock_gettime(CLOCK_THREAD_CPUTIME_ID,&time))throw std::runtime_error("CPU clock");
    return double(time.tv_sec)*1.e6+double(time.tv_nsec)*.001;
#endif
}
constexpr unsigned count=384,warmup=10,outputs=120;
struct Owner {
    ObjectOwner motion;
    WorldDraw draw;
    std::shared_ptr<const ObjectCurve> path;
};
std::uint64_t digest=14695981039346656037ull;
void hash_pose(const WorldPose &p) {
    for(auto word:std::bit_cast<std::array<std::uint32_t,sizeof(WorldPose)/4>>(p))
        digest=(digest^word)*1099511628211ull;
}
}
int main(int argc,char **argv) {
    if(argc!=3)return 2;
    const auto n=std::stoul(argv[1]);
    const std::string mode(argv[2]);
    const bool turn=mode=="turn" || mode=="both";
    const bool spin=mode=="spin" || mode=="both";
    const bool particle=spin || mode=="static"; // held angle, changing position
    if(!n || n>8 || (!turn && !particle && mode!="move"))return 2;
    std::vector<Owner> owners(count);
    std::vector<WorldPose> observed(count*n);
    for(auto &owner:owners) {
        auto &draw=owner.draw;
        if(particle)draw.space=WorldSpace::particle;
        draw.billboard={draw.model[0],draw.model[1],draw.model[2]};
        draw.particle.camera_transform=draw.model;
        draw.particle.extent_rotation={8,6,1,0};
    }
    for(unsigned tick=0;tick<warmup+outputs;++tick) {
        const VisualTime time{1,std::int64_t(tick)*nominal_tick_ns};
        for(unsigned i=0;i<owners.size();++i) {
            auto &draw=owners[i].draw;
            const auto theta=float(i)*.07f+float(tick)*.19f;
            const auto c=std::cos(theta),s=std::sin(theta);
            if(turn) {
                draw.model[0]={c,s,0,0};
                draw.model[1]={-s,c,0,0};
            }
            if(particle) {
                draw.anchor[0]=float(i+tick);
                draw.particle.translation[0]=float(tick+i);
                if(spin)draw.particle.extent_rotation={8,6,c,s};
            } else draw.model[3][0]=float(i+tick);
        }
        // Exclude input generation and the full-word hash from both timings.
        const auto start=now_us();
        for(auto &owner:owners)
            owner.path=owner.motion.publish(owner.draw,time,false,tick+1,
                particle ? ObjectCurve::all&~ObjectCurve::fog : unsigned(ObjectCurve::model));
        const auto split=now_us();
        // Offset by half a display period so all phases need interpolation.
        for(unsigned frame=0;frame<n;++frame) {
            const auto when=time.time_ns-nominal_tick_ns+(2*frame+1)*nominal_tick_ns/(2*std::int64_t(n));
            for(unsigned i=0;i<count;++i)owners[i].path->sample(observed[count*frame+i],when);
        }
        const auto end=now_us();
        if(tick>=warmup)std::printf("sample %.3f %.3f %.3f\n",split-start,end-split,end-start);
        for(const auto &row:observed)hash_pose(row);
    }
#ifdef AT1_COUNT_INTERVAL_ARCS
    // The first publication has no preceding pose. Each later interval
    // needs at most one quaternion angle and two particle headings.
    constexpr auto intervals=count*(warmup+outputs-1);
    std::printf("rotations %u headings %u\n",rotations,headings);
    if(rotations>intervals || headings>2*intervals)return 1;
#endif
    std::printf("hash %016llx\n",static_cast<unsigned long long>(digest));
}
