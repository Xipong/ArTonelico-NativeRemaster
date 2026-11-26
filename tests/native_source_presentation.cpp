// The GS ownership functions are inserted from production by the Python runner.
// Source stamps and the queue endpoint are controlled; no patched camera or
// retail executable is needed to exercise the actual presentation lifecycle.
#include "at1_widescreen.hpp"
#include "at1_atlas_dma.hpp"
#include "ps2/at1_tail_trace.hpp"
#include "ps2/native_pointer.hpp"
#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace ps2 {
struct { bool widescreen=true; } g_options;
struct PointerSubmission {std::uint64_t frame;bool matches;};
std::vector<PointerSubmission> pointer_submissions;
void native_pointer_submitted(std::uint64_t frame,bool matches) {
    pointer_submissions.push_back({frame,matches});
}
std::uint64_t current_frame=0;
std::uint64_t frame_count(){return current_frame;}
namespace at1_widescreen {
FramePresentation observed{};
std::uint64_t requested_seal{},opened_frame{};
unsigned seals{},begins{};
bool accept_begin=true;
// Controlled producer boundary. The real Patch public interface, including
// its frame-owned stamp, is used by the unmodified GS function below.
bool Patch::bind_cold_boot(std::span<const std::uint8_t>,std::string &error) {
    error.clear();enabled_=true;return true;
}
FramePresentation Patch::finish_frame(std::uint64_t frame) noexcept {
    requested_seal=frame;++seals;return observed;
}
bool Patch::begin_frame(std::uint64_t frame) noexcept {
    opened_frame=frame;++begins;return accept_begin;
}
/*PRODUCTION_MOVIE_OBSERVATION*/
Patch &session() noexcept {static Patch value;return value;}
}
namespace gs {
struct DisplayRegs {std::uint64_t marker;};
DisplayRegs display_regs(){return {0x123456789abcdef0ull};}
std::uint32_t g_present_frame=0,g_posted_presents=0;
int g_present_aspect=-1;
bool g_present_movie=false;
std::atomic<std::uint32_t> g_presented{0};
namespace queue {
enum class Role {Emulation,Vu,Render};
Role current_role=Role::Emulation;
Role &role(){return current_role;}
/*PRODUCTION_SOURCE_GRAPHICS_SUBMISSION*/
constexpr unsigned kPresent=7;
bool vu_active() { return false; }  // controlled immediate publish; tracing must not change ownership
struct Message {unsigned kind,frame,aspect;DisplayRegs regs;};
std::vector<Message> messages;
void post(unsigned kind,unsigned frame,unsigned aspect,const void *bytes,std::size_t size) {
    assert(size==sizeof(DisplayRegs));DisplayRegs regs;std::memcpy(&regs,bytes,size);
    messages.push_back({kind,frame,aspect,regs});g_presented.store(g_posted_presents+1);
}
void wait(std::atomic<std::uint32_t> &,std::uint32_t){assert(false);}
}
/*PRODUCTION_OWNERSHIP*/
}
}

namespace {
using ps2::at1_widescreen::DisplayAspect;
namespace source=ps2::at1_widescreen;
void bind() {std::string error;assert(source::session().bind_cold_boot({},error));}
void stamp(std::uint64_t frame,DisplayAspect aspect,std::uint64_t ui=0,
           std::uint64_t movie=0,std::uint64_t scene=0) {
    source::observed={};source::observed.frame_id=frame;source::observed.aspect=aspect;
    source::observed.ui_vertices=ui;source::observed.movie_draws=movie;
    source::observed.scene_observations=scene;
}
void submit(std::uint64_t frame,unsigned aspect,bool pointer) {
    const auto old_seals=source::seals,old_begins=source::begins;
    const auto old_submits=ps2::pointer_submissions.size();
    assert(ps2::gs::submit_source_aspect(frame)==aspect);
    assert(source::seals==old_seals+1 && source::requested_seal==frame);
    assert(source::begins==old_begins+1 && source::opened_frame==frame+1);
    assert(ps2::pointer_submissions.size()==old_submits+1);
    const auto observed=ps2::pointer_submissions.back();
    assert(observed.frame==frame && observed.matches==pointer);
}
}

int main(int argc,char **argv) {
    assert(argc==2);const std::string_view scenario=argv[1];
    if(scenario=="movie-scene") {
        bind();
        stamp(10,DisplayAspect::native_4_3,0,3);submit(10,1,false);
        // A retained movie picture gets no fresh strips. This is not proof
        // that its unchanged 4:3 image has become a scene.
        stamp(11,DisplayAspect::hor_plus_16_9);submit(11,1,false);
        stamp(12,DisplayAspect::hor_plus_16_9,0,0,1);submit(12,2,true);
        // Movie policy takes precedence over camera preparation in that frame.
        stamp(13,DisplayAspect::native_4_3,0,2,1);submit(13,1,false);
        stamp(14,DisplayAspect::hor_plus_16_9,2);submit(14,2,true);
        stamp(15,DisplayAspect::unsupported_mixed,2,2);submit(15,1,false);
        stamp(16,DisplayAspect::hor_plus_16_9);submit(16,1,false);
        stamp(17,DisplayAspect::unchanged);submit(17,1,false);
        // Even a positive scene observation cannot authorize another frame.
        stamp(17,DisplayAspect::hor_plus_16_9,0,0,100);submit(18,1,false);
        stamp(19,DisplayAspect::hor_plus_16_9,0,0,1);submit(19,2,true);
        // Re-presenting a source neither consumes its successor's metadata nor
        // reopens collection; its pointer still refers to the same picture.
        const auto seals=source::seals,begins=source::begins;
        stamp(20,DisplayAspect::native_4_3,0,3);
        assert(ps2::gs::submit_source_aspect(19)==2);
        assert(source::seals==seals && source::begins==begins);
        assert(ps2::pointer_submissions.back().matches);
        submit(20,1,false);
    } else if(scenario=="disabled") {
        ps2::g_options.widescreen=false;
        assert(ps2::gs::submit_source_aspect(1)==0);
        assert(ps2::pointer_submissions.back().matches);
        assert(!source::seals && !source::begins);
        ps2::g_options.widescreen=true;
        assert(ps2::gs::submit_source_aspect(2)==0);
        assert(!ps2::pointer_submissions.back().matches);
        assert(!source::seals && !source::begins);
        // The real producer hook is independent of widescreen geometry.
        source::session().movie_packet();
        ps2::current_frame=3;ps2::gs::post_present();
        assert(ps2::gs::queue::messages.back().aspect==4);
        ps2::current_frame=4;ps2::gs::post_present();
        assert(ps2::gs::queue::messages.back().aspect==0);
    } else if(scenario=="source-queue") {
        bind();
        stamp(50,DisplayAspect::native_4_3,0,4);
        ps2::current_frame=50;ps2::gs::post_present();
        assert(ps2::gs::queue::messages.size()==1);
        auto message=ps2::gs::queue::messages.back();
        assert(message.kind==ps2::gs::queue::kPresent && message.frame==50 && message.aspect==1);
        assert(message.regs.marker==0x123456789abcdef0ull);
        stamp(51,DisplayAspect::hor_plus_16_9,0,0,1);
        ps2::current_frame=51;ps2::gs::post_present();
        message=ps2::gs::queue::messages.back();
        assert(message.frame==51 && message.aspect==2);
        assert(ps2::gs::g_posted_presents==2 && source::seals==2 && source::begins==2);
    } else if(scenario=="direct-present") {
        bind();
        stamp(30,DisplayAspect::native_4_3,0,4);
        source::session().movie_packet();
        ps2::current_frame=30;ps2::gs::stamp_direct_present();
        assert(ps2::gs::g_present_frame==30 && ps2::gs::g_present_aspect==0 && ps2::gs::g_present_movie);
        stamp(31,DisplayAspect::hor_plus_16_9,0,0,1);
        ps2::current_frame=31;ps2::gs::stamp_direct_present();
        assert(ps2::gs::g_present_frame==31 && ps2::gs::g_present_aspect==1 && !ps2::gs::g_present_movie);
        assert(ps2::gs::queue::messages.empty());
        assert(source::seals==2 && source::begins==2);
    } else if(scenario=="empty-side-present" || scenario=="empty-side-direct") {
        bind();stamp(1,DisplayAspect::hor_plus_16_9,0,0,1);ps2::current_frame=1;
        namespace atlas=ps2::atlas_dma;
        atlas::SideQuad q{};atlas::WireBuffer queued;
        assert(!atlas::side_only::encode(atlas::epoch.load(),{&q,1},queued).empty());
        atlas::side_consumer=+[](const ps2::gs::State &,std::span<const atlas::SideQuad>){};
        atlas::side_only_publisher=+[](std::uint64_t,std::span<const atlas::SideQuad>){return true;};
        atlas::sides::stage(0x1000000,atlas::sides::scratch_base,q);
        assert(atlas::sides::pending.empty_frontier);
        if(scenario=="empty-side-present")ps2::gs::post_present();else ps2::gs::stamp_direct_present();
        assert(!atlas::sides::pending.empty_frontier && atlas::sides::pending.count==1);
        atlas::sides::stage(0x1000000,atlas::sides::scratch_base,q);
        assert(!atlas::sides::pending.empty_frontier && atlas::sides::pending.count==2);
        assert(!atlas::sides::finish_empty(0x1000000,atlas::sides::scratch_base));
        unsigned delivered=0;
        assert(atlas::side_only::consume(queued,[&](auto batch){delivered+=batch.size();}) && delivered==1);
        atlas::sides::stage(0x1000000,atlas::sides::scratch_base,q);
        assert(atlas::sides::finish_empty(0x1000000,atlas::sides::scratch_base));
    } else if(scenario=="missing-frame") {
        bind();
        stamp(1,DisplayAspect::hor_plus_16_9,0,0,1);submit(1,2,true);
        source::observed={};submit(2,1,false);
        stamp(3,DisplayAspect::hor_plus_16_9);submit(3,1,false);
        stamp(4,DisplayAspect::hor_plus_16_9,1);submit(4,2,true);
    } else if(scenario=="frame-open-failure") {
        bind();stamp(1,DisplayAspect::hor_plus_16_9,0,0,1);source::accept_begin=false;
        bool threw=false;
        try{ps2::gs::submit_source_aspect(1);}catch(const std::runtime_error &){threw=true;}
        assert(threw && ps2::pointer_submissions.empty());
    } else {assert(false);}
    std::puts("native source presentation PASS");
}
