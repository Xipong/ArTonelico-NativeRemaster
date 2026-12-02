// Replay the A trace's ordering at the exact native loop/GPU gate/host pump.
// The clock, ring I/O and GPU retained picture state are controlled here.
#include "presentation.hpp"
#include "ps2/at1_tail_trace.hpp"
#include "ps2/native_pointer.hpp"
#include "render/gpu/gpu.hpp"
#include <cassert>
#include <cstring>
#include <deque>
#include <iostream>
#include <utility>

namespace hp = host_presentation;
using namespace std::chrono;
using Frames = std::vector<std::uint64_t>;
auto now = hp::Clock::time_point{};
Frames shown, retired;
bool g_scheduled_gpu=true, g_menu_redraw=false, g_window=true;
constexpr unsigned SDL_WINDOW_MINIMIZED=1, SDL_WINDOW_HIDDEN=2;
unsigned SDL_GetWindowFlags(bool){return 0;}

namespace ps2 {
Options g_options;
namespace renderer {
namespace queue {
#include "source_queue_types.hpp"
constexpr std::uint32_t timeline=41;
struct Header { unsigned type,arg0,arg1{},epoch=timeline; };
struct Ring {
    std::deque<Header> pending;
    unsigned pops=0, wakes=0;
    nanoseconds message_cost{};
    std::size_t world_draws{};
    bool producer_waiting_for_space() const { return pressure; }
    bool pressure{};
    scene_source::Frame packet{};
    bool peek(Header &h,const std::uint8_t *&payload) {
        if (pending.empty()) return false;
        h=pending.front();
        packet={h.arg0,h.epoch,0};
        payload=reinterpret_cast<const std::uint8_t *>(&packet);
        return true;
    }
    void pop(Header h) {
        assert(pending.front().type==h.type && pending.front().arg0==h.arg0);
        pending.pop_front(); ++pops;
    }
} ring;
Ring &render(){return ring;}
void notify(std::atomic<unsigned> &){++ring.wakes;}
}
std::atomic<unsigned> g_received_sources{0};
namespace gpu {
bool g_scheduled_presentation=true,g_scheduled_window_visible=true,g_surface=true,allow_submit=true;
unsigned g_surface_width=1,g_surface_height=1;
std::atomic<bool> g_device_lost{false},g_present_inflight{false};
std::atomic<std::uint64_t> g_pending_present_source{0};
auto &g_pending_present_frame=g_pending_present_source;
std::uint64_t g_canonical_worker_source{};
std::size_t pending_world_draws(){return queue::render().world_draws;}
std::uint64_t pending_original_token() {
    const auto frame=g_pending_present_frame.load();
    return frame ? native_pointer_source(queue::timeline,frame) : 0;
}
std::uint64_t pending_original_frame(){return g_pending_present_frame.load();}
namespace post {
bool busy{};
unsigned armed{};
bool try_idle(){return !busy;}
void request_idle_wake(){++armed;}
}
struct {
    unsigned indexed{};
    bool try_spare() const {
        assert(!post::busy);
        return indexed<1;
    }
} g_live_submissions;
struct RetainedPicture {
    bool available{};
    std::uint64_t frame{},revision{};
    hp::SourceEdge::MotionTiming original_timing;
    hp::Clock::time_point motion_deadline{};
} g_picture{};
using PresentationClock=hp::Clock;
namespace motion {
bool enabled(){return hp::source_edge.motion_hz()!=0;}
bool owns_held_source(std::uint64_t,PresentationClock::time_point){return false;}
}
std::optional<RetainedPicture> delayed_picture;
const RetainedPicture &scheduled_picture(){return delayed_picture ? *delayed_picture : g_picture;}
std::uint64_t g_motion_shown_successor_revision{};
bool scheduled_picture_needs_present(){return g_pending_present_frame.load()!=0;}
bool scheduled_repeat_due(){return false;}
bool midpoint_drawable=false;
bool pending_midpoint_turn(){return std::exchange(midpoint_drawable,false);}
bool canonical_worker_wait=false;
bool hold_for_canonical_present(){return canonical_worker_wait;}
void suspend_presentation(){assert(false);}
ScheduledMotionPair scheduled_motion_pair(){return {};}
hp::Clock::time_point scheduled_source_deadline(){
    const auto &timing=g_picture.original_timing;
    if (timing.epoch && timing.epoch==hp::source_edge.timing_epoch())
        return hp::boundary.original_deadline(timing.deadline,timing.nominal_period,timing.epoch);
    return g_picture.motion_deadline;
}
PictureAdmission present_scheduled_picture(bool allow_repeat,bool redraw,const ScheduledMotionSlot *slot){
    assert(!allow_repeat && !redraw && !slot);
    if (!allow_submit) return PictureAdmission::rejected;
    const auto stamp=scheduled_picture().original_timing;
    const bool admitted=stamp.epoch
        ? hp::boundary.begin_original(stamp.deadline,stamp.nominal_period,stamp.epoch,::now)
        : hp::boundary.begin(::now);
    if (!admitted) return PictureAdmission::rejected;
    const auto frame=g_pending_present_frame.exchange(0);
    assert(frame!=0);
    shown.push_back(frame);
    delayed_picture.reset();
    hp::boundary.completed(true,::now);
    return PictureAdmission::completed;
}
void seal(unsigned frame){
    if (const auto unseen=g_pending_present_frame.exchange(frame)) retired.push_back(unseen);
    g_picture={true,frame,g_picture.revision+1,{}};
}
bool scheduled_picture_available(){
    const auto &picture=scheduled_picture();
    return g_scheduled_presentation && picture.available && g_surface && g_surface_width && g_surface_height &&
        !g_device_lost && hp::source_edge.eligible(picture.frame) && ::now>=picture.motion_deadline;
}
}
}
std::uint32_t picture_frame(){return static_cast<std::uint32_t>(renderer::gpu::g_picture.frame);}
}

#include "source_turn_slice.hpp"

namespace renderer=ps2::renderer;
namespace gpu=renderer::gpu;
namespace q=renderer::queue;
using ps2::Rendered;
struct Fixture {
    [[maybe_unused]] hp::SourceTurn source_turn;
    Fixture(int cap=240){
        ps2::g_options.pal = false;
        now=hp::Clock::time_point{}+100ms;
        hp::source_edge.configure_motion(0);
        hp::source_edge.release(11);
        hp::boundary.configure(0);hp::boundary.configure(cap);
        gpu::g_scheduled_presentation=gpu::g_scheduled_window_visible=gpu::g_surface=gpu::allow_submit=true;
        gpu::g_device_lost=gpu::g_present_inflight=false;
        gpu::g_picture={};gpu::g_pending_present_frame=0;gpu::midpoint_drawable=false;gpu::canonical_worker_wait=false;
        gpu::g_motion_shown_successor_revision=0;
        gpu::g_live_submissions={};
        gpu::delayed_picture.reset();
        gpu::post::busy=false;
        gpu::post::armed=0;
        shown.clear();retired.clear();q::ring={};renderer::g_received_sources=0;
        assert(hp::boundary.begin(now)); // f9 uses the slot before f10 is sealed
        now+=3ms;
        hp::source_edge.defer(10);assert(hp::source_edge.release(10));
        q::ring.pending.push_back({q::kPresent,10});
        assert(renderer::render_turn(source_turn)==Rendered::presented);
        service_gpu_presentation(false);
        assert(gpu::g_pending_present_frame==10 && shown.empty());
        hp::source_edge.defer(11);
        q::ring.pending.push_back({q::kPresent,11});
    }
    Rendered render(){return renderer::render_turn(source_turn);}
    void stamp_predecessor(hp::Clock::time_point natural, hp::Clock::duration period) {
        hp::source_edge.configure_motion(0,0,true);
        const auto epoch=hp::source_edge.timing_epoch();
        hp::source_edge.time_motion_source(epoch,10,natural,period);
        gpu::g_picture.original_timing=hp::source_edge.original_timing(10);
    }
    void stamp_motion_predecessor(hp::Clock::time_point due) {
        constexpr auto period=16'666'666ns;
        hp::source_edge.configure_motion(240);
        hp::source_edge.time_motion_source(hp::source_edge.timing_epoch(),10,due-period,period);
        gpu::g_picture.motion_deadline=due;
    }
};

int main(int argc,char **){
    {
        Fixture f;
        q::ring.pending.push_front({q::kWorldScene,0});
        now+=1ms; // f11 arrives ~0.167 ms before the lawful slot; its edge is still held
        if(f.render()!=Rendered::busy || gpu::g_pending_present_frame!=10) {
            std::cerr<<"source 10 replaced before its first legal present slot\n";
            return 1;
        }
        assert(q::ring.pops==2 && q::ring.wakes==1 && renderer::g_received_sources==1 && retired.empty());
        assert(q::ring.pending.size()==1 && q::ring.pending.front().arg0==11);
        service_gpu_presentation(false);
        assert(shown.empty()); // capped, no early ACK
        now=hp::boundary.deadline();
        service_gpu_presentation(false); // normal host turn before another native item
        assert(shown==Frames{10});
        assert(f.render()==Rendered::presented && q::ring.wakes==2);
        service_gpu_presentation(false);
        assert(shown==Frames{10}); // sealing f11 did not publish or present it early
        now+=11ms;assert(hp::source_edge.release(11));
        service_gpu_presentation(false);
        service_gpu_presentation(true);
        assert((shown==Frames{10,11}) && retired.empty());
    }
    if (argc>1) {
        Fixture f;
        constexpr auto period=16'666'666ns;
        hp::source_edge.configure_motion(240);
        const auto due=hp::boundary.deadline()+300us;
        hp::source_edge.time_motion_source(hp::source_edge.timing_epoch(),10,due-period,period);
        gpu::g_picture.motion_deadline=due;
        assert(hp::source_edge.release(11));
        q::ring.pending.push_front({q::kWorldScene,0});
        q::ring.message_cost=11ms;

        now=due-100us;
        assert(f.render()==Rendered::source_turn && now==due-100us && shown.empty());
        service_gpu_presentation(false);
        assert(shown.empty());
        now=due;
        service_gpu_presentation(false);
        assert(shown==Frames{10} && retired.empty());
        assert(f.render()==Rendered::busy && now==due+11ms);
        assert(f.render()==Rendered::presented);
        now+=5ms;
        service_gpu_presentation(false);
        assert((shown==Frames{10,11}) && retired.empty());
        return 0;
    }
    {
        Fixture f;
        now-=2ms;  // No ordinary source turn is due.
        q::ring.pending.push_front({q::kWorldScene,0});
        gpu::midpoint_drawable=true; // the owner has a finished, drawable midpoint
        assert(f.render()==Rendered::busy && q::ring.pending.front().type==q::kWorldScene);
        assert(q::ring.pops==1 && renderer::g_received_sources==1);
        assert(f.render()==Rendered::presented && q::ring.pending.empty());
    }
    {
        Fixture f;
        now-=2ms;
        gpu::midpoint_drawable=true;
        assert(f.render()==Rendered::presented && q::ring.pending.empty());
        assert(gpu::midpoint_drawable); // markers never consume an optional turn
    }
    for (int cap : {30,60,240}) {
        Fixture f(cap);
        if(cap==60) now=hp::boundary.deadline()-100us; // equal rate, even a near slot does not stall the renderer
        if(cap==240) now-=1ms; // more than 2 ms to a legal slot
        assert(f.render()==Rendered::presented && retired==Frames{10});
    }
    {
        Fixture f(60);
        const auto held_slot=hp::boundary.deadline();
        now=held_slot-7ms;
        f.stamp_predecessor(held_slot-10ms,16666666ns);
        q::ring.message_cost=10ms; // the successor's native world seal
        assert(f.render()==Rendered::source_turn && now==held_slot-7ms);
        assert(f.source_turn.clocked_deadline()==held_slot);
        assert(q::ring.pending.front().arg0==11 && q::ring.pops==1);
        service_gpu_presentation(false);
        assert(shown.empty());

        now=held_slot;
        service_gpu_presentation(false);
        assert(shown==Frames{10});
        const auto successor_slot=hp::boundary.deadline();
        assert(f.render()==Rendered::presented && now==held_slot+10ms);
        assert(now<successor_slot && q::ring.pending.empty());
        assert(hp::source_edge.release(11));
        service_gpu_presentation(false);
        assert(shown==Frames{10});
        now=successor_slot;
        service_gpu_presentation(false);
        assert((shown==Frames{10,11}) && retired.empty());
    }
    {
        Fixture f(60);
        const auto held_slot=hp::boundary.deadline();
        now=held_slot-13ms;
        f.stamp_predecessor(held_slot-16ms,16666666ns);
        const auto epoch=hp::source_edge.timing_epoch();
        hp::source_edge.time_motion_source(epoch,9,held_slot-33ms,16666666ns);
        hp::source_edge.time_motion_source(epoch,11,held_slot+1ms,16666666ns);
        f.source_turn.observe_world_seal(9,500,13ms);
        q::ring.world_draws=500;
        q::ring.message_cost=14ms;
        assert(f.render()==Rendered::source_turn && now==held_slot-13ms);
        assert(q::ring.pops==1 && q::ring.pending.front().arg0==11 && shown.empty());
        now=held_slot;
        service_gpu_presentation(false);
        assert(shown==Frames{10});
        assert(f.render()==Rendered::presented && now==held_slot+14ms);
        assert(hp::source_edge.release(11));
        const auto successor_slot=hp::boundary.deadline();
        assert(now<successor_slot);
        now=successor_slot;
        service_gpu_presentation(false);
        assert((shown==Frames{10,11}) && retired.empty());
    }
    for (const auto veto : {0,1,2,3,4}) {
        Fixture f(60);
        const auto slot=hp::boundary.deadline();
        now=slot-13ms;
        f.stamp_predecessor(slot-16ms,16666666ns);
        const auto epoch=hp::source_edge.timing_epoch();
        hp::source_edge.time_motion_source(epoch,9,slot-33ms,16666666ns);
        if (veto!=2) hp::source_edge.time_motion_source(epoch,11,slot+1ms,16666666ns);
        f.source_turn.observe_world_seal(9,500,veto==3 ? 15ms : 13ms);
        q::ring.world_draws=veto==1 ? 700 : veto==4 ? 0 : 500;
        q::ring.pressure=veto==0;
        // Backpressure, a larger world, no exact next stamp, an overlong
        // prior seal or a light batch all leave the existing guard in place.
        assert(f.render()==Rendered::presented && q::ring.pending.empty());
    }
    {
        Fixture f(60);
        const auto slot=hp::boundary.deadline();
        now=slot-9ms; // more than half the exact source period
        f.stamp_predecessor(slot-10ms,16666666ns);
        gpu::post::busy=true;
        gpu::g_live_submissions.indexed=1;
        assert(f.render()==Rendered::presented && retired==Frames{10});
    }
    {
        Fixture f(60);
        const auto slot=hp::boundary.deadline();
        now=slot-7ms;
        hp::source_edge.configure_motion(0,0,true); // no exact preceding stamp
        assert(f.render()==Rendered::presented && retired==Frames{10});
    }
    for (bool replace_epoch : {false,true}) {
        Fixture f(replace_epoch ? 60 : 240);
        const auto slot=hp::boundary.deadline();
        now=slot-3ms;
        f.stamp_predecessor(slot-5ms,16666666ns);
        assert(f.render()==Rendered::source_turn);
        hp::source_edge.configure_motion(0);
        if (replace_epoch) f.stamp_predecessor(slot-5ms,16666666ns);
        now=slot-100us; // the old turn would have covered this probe
        assert(f.render()==Rendered::presented && retired==Frames{10});
    }
    {
        Fixture f(60);
        const auto slot=hp::boundary.deadline();
        now=slot-7ms;
        f.stamp_predecessor(slot-10ms,16666666ns);
        gpu::allow_submit=false;
        assert(f.render()==Rendered::source_turn);
        now=slot+249us;
        assert(f.render()==Rendered::busy);
        now=slot+250us;
        assert(f.render()==Rendered::presented && retired==Frames{10});
    }
    {
        Fixture f;
        now=hp::boundary.deadline();
        gpu::g_motion_shown_successor_revision=gpu::g_picture.revision;
        assert(hp::source_edge.release(11));
        assert(f.render()==Rendered::busy && q::ring.pending.front().arg0==11);
        assert(q::ring.pops==1 && shown.empty() && retired.empty());
        service_gpu_presentation(false);
        service_gpu_presentation(false);
        assert(shown==Frames{10} && f.render()==Rendered::presented && retired.empty());
    }
    {
        Fixture f;
        now=hp::boundary.deadline();
        gpu::g_motion_shown_successor_revision=gpu::g_picture.revision+1; // unrelated or replaced seal
        assert(hp::source_edge.release(11));
        assert(f.render()==Rendered::presented && retired==Frames{10} && shown.empty());
    }
    {
        Fixture f;
        gpu::allow_submit=false;
        const auto slot=hp::boundary.deadline();
        now=slot-100us;
        assert(f.render()==Rendered::busy);
        now=slot;service_gpu_presentation(false);
        assert(f.render()==Rendered::busy && shown.empty());
        now=slot+250us;
        assert(f.render()==Rendered::presented && retired==Frames{10}); // no moving retry deadline
        assert(q::ring.pending.empty() && q::ring.wakes==2);
    }
    for (int veto=0;veto<6;++veto) {
        Fixture f;
        now=hp::boundary.deadline()-100us;
        if(veto==0) gpu::g_scheduled_window_visible=false;
        if(veto==1) gpu::g_scheduled_presentation=false;
        if(veto==2) gpu::g_device_lost=true;
        if(veto==3) gpu::g_present_inflight=true;
        if(veto==4) assert(hp::source_edge.release(11));
        if(veto==5) gpu::g_pending_present_frame=0; // pixels a repeat can reuse aren't a source token
        assert(f.render()==Rendered::presented && q::ring.pending.empty());
    }
    // The real render-ring ingress must yield after an expensive complete
    // message, even with fewer than eight items and a ready picture waiting.
    // These costs are controlled wall time, not a hardware timing claim.
    for (const auto cost : {250us, 2000us, 20000us}) {
        Fixture f;
        q::ring.pending.clear();
        q::ring.message_cost=cost;
        for (unsigned i=0;i<7;++i) q::ring.pending.push_back({q::kWorldScene,i});
        const auto begin=now;
        if (renderer::render_turn(f.source_turn,.25)!=Rendered::busy ||
            q::ring.pending.size()!=6 || now-begin!=cost) {
            std::cerr<<"render slice crossed its budget before returning to the presenter\n";
            return 2;
        }
        now=std::max(now,hp::boundary.deadline());
        service_gpu_presentation(false);
        assert(shown==Frames{10}); // host gets a legal turn before the next item
        assert(renderer::g_received_sources==1 && q::ring.wakes==1); // no second transport credit
        for (unsigned i=1;i<7;++i) {
            assert(q::ring.pending.front().arg0==i); // FIFO ownership survives the yield
            const auto result=renderer::render_turn(f.source_turn,0.0);
            assert(result==(i==6 ? Rendered::idle : Rendered::busy));
        }
        assert(q::ring.pending.empty()); // a zero budget still makes progress
    }
    {
        Fixture f;
        q::ring.pending.clear();
        q::ring.message_cost=100us;
        for (unsigned i=0;i<7;++i) q::ring.pending.push_back({q::kWorldScene,i});
        const auto begin=now;
        assert(renderer::render_turn(f.source_turn,.25)==Rendered::busy);
        assert(now-begin==300us && q::ring.pending.size()==4);
    }
    {
        Fixture f;
        assert(hp::source_edge.release(11)); // the old source-turn rule can no longer hold it
        q::ring.pending.push_front({q::kWorldScene,0});
        gpu::canonical_worker_wait=true;
        assert(f.render()==Rendered::busy && q::ring.pops==2 && q::ring.wakes==1);
        assert(q::ring.pending.size()==1 && q::ring.pending.front().arg0==11);
        assert(shown.empty() && retired.empty() && gpu::g_pending_present_frame==10);
        gpu::canonical_worker_wait=false;
        now=std::max(now,hp::boundary.deadline());
        service_gpu_presentation(false);
        assert(shown==Frames{10} && f.render()==Rendered::presented && q::ring.pending.empty());
    }
    for (const auto kind : {q::kWorldScene,q::kAuthoredScene,q::kNativeUi}) {
        Fixture f(60);
        const auto due=hp::boundary.deadline();
        now=due-292us;
        f.stamp_predecessor(due-10ms,16666666ns);
        q::ring.pending.push_front({kind,0});
        q::ring.message_cost=31ms;

        // A completed native draw can take 31 ms, even as the first item of a short slice.
        if (renderer::render_turn(f.source_turn,.292)!=Rendered::source_turn || now!=due-292us ||
            q::ring.pending.front().type!=kind) {
            std::cerr<<"next native draw crossed the prepared original's presentation deadline\n";
            return 3;
        }
        service_gpu_presentation(false);
        assert(shown.empty());

        now=due;
        assert(renderer::render_turn(f.source_turn,.292)==Rendered::busy);
        assert(now==due && q::ring.pending.front().type==kind);
        service_gpu_presentation(false);
        assert(shown==Frames{10} && retired.empty());

        assert(renderer::render_turn(f.source_turn,.292)==Rendered::busy);
        assert(now==due+31ms && q::ring.pending.front().arg0==11);
        assert(shown==Frames{10} && retired.empty());
    }
    for (const auto kind : {q::kWorldScene,q::kAuthoredScene,q::kNativeUi}) for (bool pressure : {false,true}) {
        Fixture f(60);
        const auto due=hp::boundary.deadline();
        now=due;
        f.stamp_predecessor(due-10ms,16666666ns);
        q::ring.pending.push_front({kind,0});
        q::ring.message_cost=31ms;
        q::ring.pressure=pressure;
        gpu::allow_submit=false;

        assert(renderer::render_turn(f.source_turn,.292)==Rendered::busy);
        assert(now==due && q::ring.pending.front().type==kind);
        service_gpu_presentation(false);
        assert(shown.empty());
        assert(renderer::render_turn(f.source_turn,.292)==Rendered::busy);
        assert(now==due+31ms && q::ring.pending.front().arg0==11);
        assert(shown.empty() && retired.empty());
    }
    for (const auto kind : {q::kWorldScene,q::kAuthoredScene,q::kNativeUi}) {
        Fixture f(60);
        const auto due=hp::boundary.deadline();
        now=due-292us;
        f.stamp_predecessor(due-10ms,16666666ns);
        q::ring.pending.push_front({kind,0});
        q::ring.message_cost=31ms;
        q::ring.pressure=true;

        assert(renderer::render_turn(f.source_turn,.292)==Rendered::busy);
        assert(now==due-292us+31ms && q::ring.pending.front().arg0==11);
        assert(shown.empty() && retired.empty());
    }
    {
        Fixture f;
        const auto due=hp::boundary.deadline()+16ms;
        now=due-9ms;
        f.stamp_motion_predecessor(due);
        q::ring.pressure=true;
        gpu::g_live_submissions.indexed=1;
        gpu::post::busy=true;
        assert(f.render()==Rendered::source_turn && gpu::post::armed==1);
        gpu::post::busy=false;
        assert(f.render()==Rendered::source_turn && now==due-9ms);
        assert(q::ring.pending.front().arg0==11 && renderer::g_received_sources==1);
        service_gpu_presentation(false);
        assert(shown.empty() && retired.empty());

        now=due;
        service_gpu_presentation(false);
        assert(shown==Frames{10} && retired.empty());
        assert(f.render()==Rendered::presented && q::ring.pending.empty());
        now=hp::boundary.deadline();
        assert(hp::source_edge.release(11));
        service_gpu_presentation(false);
        assert((shown==Frames{10,11}) && retired.empty());
    }
    for (const auto allow_present : {true,false}) {
        Fixture f;
        const auto due=hp::boundary.deadline()+16ms;
        now=due-9ms;
        f.stamp_motion_predecessor(due);
        // The latest scene is already sealed while the scheduled original
        // is the older retained image. The ordinary successor gate uses the latest scene.
        gpu::delayed_picture=gpu::g_picture;
        gpu::g_picture.frame=11;
        q::ring.pending.front().arg0=12;
        gpu::g_live_submissions.indexed=1;
        assert(f.render()==Rendered::source_turn && now==due-9ms);
        now=due;
        assert(f.render()==Rendered::busy && q::ring.pending.front().arg0==12);
        gpu::allow_submit=allow_present;
        service_gpu_presentation(false);
        assert(shown==(allow_present ? Frames{10} : Frames{}));
        assert(f.render()==Rendered::presented && q::ring.pending.empty());
    }
    for (const auto mode : {0,1,2}) {
        Fixture f;
        const auto due=hp::boundary.deadline()+16ms;
        now=due-9ms;
        f.stamp_motion_predecessor(due);
        gpu::g_live_submissions.indexed=mode==0 ? 0u : 1u;
        if (mode==1) q::ring.pending.front().epoch=q::timeline+1;
        if (mode==2) q::ring.pending.front().arg1=4; // movie cut
        assert(f.render()==Rendered::presented && q::ring.pending.empty());
    }
}
