// Replay the A trace's ordering at the exact GS loop/GPU gate/host pump. Only
// the clock, ring I/O and WGPU completion are controlled by this fixture.
#include "presentation.hpp"
#include "ps2/at1_tail_trace.hpp"
#include <cassert>
#include <deque>
#include <iostream>

namespace hp = host_presentation;
using namespace std::chrono;
using Frames = std::vector<std::uint64_t>;
auto now = hp::Clock::time_point{};
Frames shown, retired;
bool g_scheduled_gpu=true, g_menu_redraw=false, g_window=true;
constexpr unsigned SDL_WINDOW_MINIMIZED=1, SDL_WINDOW_HIDDEN=2;
unsigned SDL_GetWindowFlags(bool){return 0;}

namespace ps2 {
// The unguarded negative control intentionally removes the sole options use.
struct { bool pal=false; } g_options [[maybe_unused]];
enum class Rendered { idle, presented, busy };
namespace gs {
namespace queue {
constexpr unsigned kGif=1,kPresent=6;
struct Header { unsigned type,arg0; };
struct Ring {
    std::deque<Header> pending;
    unsigned pops=0, wakes=0;
    bool peek(Header &h,const std::uint8_t *&) {
        if (pending.empty()) return false;
        h=pending.front(); return true;
    }
    void pop(Header h) {
        assert(pending.front().type==h.type && pending.front().arg0==h.arg0);
        pending.pop_front(); ++pops;
    }
} ring;
Ring &render(){return ring;}
void notify(std::atomic<unsigned> &){++ring.wakes;}
}
std::atomic<unsigned> g_presented{0};
namespace gpu {
bool g_scheduled_presentation=true,g_scheduled_window_visible=true,g_surface=true,allow_submit=true;
unsigned g_surface_width=1,g_surface_height=1;
std::atomic<bool> g_device_lost{false},g_present_inflight{false};
std::atomic<std::uint64_t> g_pending_present_frame{0};
struct { bool available; std::uint64_t frame; } g_picture{};
struct { bool group; } g_owned_midpoint{};
bool scheduled_picture_needs_present(){return g_pending_present_frame.load()!=0;}
bool scheduled_repeat_due(){return false;}
void suspend_presentation(){assert(false);}
bool present_scheduled_picture(bool allow_repeat,bool redraw){
    assert(!allow_repeat && !redraw);
    if (!allow_submit || !hp::boundary.begin(now)) return false;
    const auto frame=g_pending_present_frame.exchange(0);
    assert(frame!=0);
    shown.push_back(frame);
    hp::boundary.completed(true,now);
    return true;
}
void seal(unsigned frame){
    if (const auto unseen=g_pending_present_frame.exchange(frame)) retired.push_back(unseen);
    g_picture={true,frame};
}
bool scheduled_picture_available();
}
}
std::uint32_t picture_frame(){return static_cast<std::uint32_t>(gs::gpu::g_picture.frame);}
}

#include "source_turn_slice.hpp"

namespace gs=ps2::gs;
namespace gpu=gs::gpu;
namespace q=gs::queue;
using ps2::Rendered;
struct Fixture {
    [[maybe_unused]] hp::SourceTurn source_turn;
    Fixture(int cap=240){
        now=hp::Clock::time_point{}+100ms;
        hp::source_edge.release(11);
        hp::boundary.configure(0);hp::boundary.configure(cap);
        gpu::g_scheduled_presentation=gpu::g_scheduled_window_visible=gpu::g_surface=gpu::allow_submit=true;
        gpu::g_device_lost=gpu::g_present_inflight=false;
        gpu::g_owned_midpoint={};gpu::g_picture={};gpu::g_pending_present_frame=0;
        shown.clear();retired.clear();q::ring={};gs::g_presented=0;
        assert(hp::boundary.begin(now)); // f9 uses the slot before f10 is sealed
        now+=3ms;
        hp::source_edge.defer(10);assert(hp::source_edge.release(10));
        q::ring.pending.push_back({q::kPresent,10});
        assert(gs::render_turn(source_turn)==Rendered::presented);
        service_gpu_presentation(false);
        assert(gpu::g_pending_present_frame==10 && shown.empty());
        hp::source_edge.defer(11);
        q::ring.pending.push_back({q::kPresent,11});
    }
    Rendered render(){return gs::render_turn(source_turn);}
};

int main(){
    {
        Fixture f;
        q::ring.pending.push_front({q::kGif,0});
        now+=1ms; // f11 arrives ~0.167 ms before the lawful slot; its edge is still held
        if(f.render()!=Rendered::busy || gpu::g_pending_present_frame!=10) {
            std::cerr<<"source 10 replaced before its first legal present slot\n";
            return 1;
        }
        assert(q::ring.pops==2 && q::ring.wakes==1 && gs::g_presented==1 && retired.empty());
        assert(q::ring.pending.size()==1 && q::ring.pending.front().arg0==11);
        service_gpu_presentation(false);
        assert(shown.empty()); // capped, no early ACK
        now=hp::boundary.deadline();
        service_gpu_presentation(false); // normal host turn before another GS item
        assert(shown==Frames{10});
        assert(f.render()==Rendered::presented && q::ring.wakes==2);
        service_gpu_presentation(false);
        assert(shown==Frames{10}); // sealing f11 did not publish or present it early
        now+=11ms;assert(hp::source_edge.release(11));
        service_gpu_presentation(false);
        service_gpu_presentation(true);
        assert((shown==Frames{10,11}) && retired.empty());
    }
    for (int cap : {30,60,240}) {
        Fixture f(cap);
        if(cap==60) now=hp::boundary.deadline()-100us; // equal rate, even a near slot does not stall GS
        if(cap==240) now-=1ms; // more than 2 ms to a legal slot
        assert(f.render()==Rendered::presented && retired==Frames{10});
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
    for (int veto=0;veto<7;++veto) {
        Fixture f;
        now=hp::boundary.deadline()-100us;
        if(veto==0) gpu::g_scheduled_window_visible=false;
        if(veto==1) gpu::g_scheduled_presentation=false;
        if(veto==2) gpu::g_device_lost=true;
        if(veto==3) gpu::g_present_inflight=true;
        if(veto==4) gpu::g_owned_midpoint.group=true;
        if(veto==5) assert(hp::source_edge.release(11));
        if(veto==6) gpu::g_pending_present_frame=0; // pixels a repeat can reuse aren't a source token
        assert(f.render()==Rendered::presented && q::ring.pending.empty());
    }
}
