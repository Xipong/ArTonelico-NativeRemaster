// The GS ownership functions are inserted from production by the Python runner.
// Source stamps and the queue endpoint are controlled; no patched camera or
// retail executable is needed to exercise the actual presentation lifecycle.
#include "at1_widescreen.hpp"
#include "at1_dialogue_scene.hpp"
#include "at1_display_resources.hpp"
#include "at1_scene_source.hpp"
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
std::uint64_t current_frame=0, current_cycles=0;
inline constexpr std::uint64_t kEeClock=294'912'000;
std::uint64_t now(){return current_cycles;}
std::uint64_t frame_count(){return current_frame;}
namespace kernel {
unsigned pictures{};
void pace_picture(){++pictures;}
}
namespace hw {
std::vector<unsigned> interrupts;
void intc_raise(unsigned n){interrupts.push_back(n);}
}
namespace at1_scene_capture {void reset_battle_hse(){}}
namespace q38_source {void invalidate(){}}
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
DisplayRegs compatibility_scanout{0x123456789abcdef0ull};
DisplayRegs display_regs(){return compatibility_scanout;}
std::uint32_t g_published_sources=0;
scene_source::Frame g_source_frame;
/*PRODUCTION_SOURCE_STATE*/
bool g_present_movie=false;
std::optional<::at1::display_resources::Turn> g_native_display_control;
at1::camera::AspectRatio g_next_scene_aspect=at1::camera::classic_aspect;
std::atomic<std::uint32_t> g_received_sources{0};
std::uint64_t g_pmode{},g_smode1{},g_smode2{},g_srfsh{},g_synch1{},g_synch2{},g_syncv{},
    g_dispfb[2]{},g_display[2]{},g_extbuf{},g_extdata{},g_extwrite{},g_bgcolor{},
    g_csr{},g_imr{},g_busdir{},g_siglblid{};
unsigned g_finish_pending{},g_finish_queued{},soft_resets{};
bool trace_display(){return false;}
bool trace_finish(){return false;}
void raise(unsigned mask){g_csr|=mask;}
void soft_reset(){++soft_resets;}
namespace queue {
constexpr unsigned kPresent=7, kSoftReset=8;
bool active() { return false; }
bool ingress_active() { return false; }  // controlled immediate publish; tracing must not change ownership
struct Message {unsigned kind,frame,aspect;DisplayRegs scanout;scene_source::Frame source;::at1::camera::AspectRatio next_scene_aspect;};
std::vector<Message> messages;
void post(unsigned kind,unsigned frame,unsigned aspect,const void *bytes,std::size_t size) {
    assert(size==sizeof(QueuedPicture));QueuedPicture picture;std::memcpy(&picture,bytes,size);
    messages.push_back({kind,frame,aspect,picture.scanout,picture.source,picture.next_scene_aspect});
    g_received_sources.store(g_published_sources+1);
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
        constexpr ::at1::camera::AspectRatio deck{1280,800}, odd{1601,991};
        ::at1::camera::request_aspect(deck);
        ps2::current_cycles=ps2::kEeClock*5+ps2::kEeClock/60;
        ps2::current_frame=50;ps2::gs::post_present();
        assert(ps2::gs::queue::messages.size()==1);
        auto message=ps2::gs::queue::messages.back();
        assert(message.kind==ps2::gs::queue::kPresent && message.frame==50 && message.aspect==1);
        assert(message.scanout.marker==0x123456789abcdef0ull);
        assert(message.source.token==50);
        assert(message.next_scene_aspect==deck && ::at1::camera::active_x_scale()==::at1::camera::x_scale(deck));
        ::at1::camera::request_aspect(odd);
        stamp(51,DisplayAspect::hor_plus_16_9,0,0,1);
        ps2::current_cycles+=ps2::kEeClock/60+1; // exact EE timing, not the frame ordinal
        ps2::gs::compatibility_scanout.marker=0x40;
        ps2::current_frame=51;ps2::gs::post_present();
        message=ps2::gs::queue::messages.back();
        assert(message.frame==51 && message.aspect==2 && message.next_scene_aspect==odd);
        assert(ps2::gs::queue::messages.front().next_scene_aspect==deck);
        assert(message.scanout.marker==0x40 && message.source.token==51);
        assert(message.source.epoch==0 && message.source.time_ns==5'033'333'336);
        assert(ps2::gs::queue::messages.front().source.time_ns==5'016'666'666);
        assert(ps2::gs::queue::messages.front().scanout.marker==0x123456789abcdef0ull);
        assert(ps2::gs::source_time_ns(0)==0 && ps2::gs::source_time_ns(UINT64_MAX)==-1);
        assert(ps2::gs::g_published_sources==2 && source::seals==2 && source::begins==2);
    } else if(scenario=="direct-present") {
        bind();
        stamp(30,DisplayAspect::native_4_3,0,4);
        source::session().movie_packet();
        ps2::current_frame=30;ps2::gs::stamp_direct_present();
        assert(ps2::gs::present_frame()==30 && ps2::gs::g_source_frame.time_ns==-1 && ps2::gs::g_present_aspect==0 && ps2::gs::g_present_movie);
        stamp(31,DisplayAspect::hor_plus_16_9,0,0,1);
        ps2::current_frame=31;ps2::gs::stamp_direct_present();
        assert(ps2::gs::present_frame()==31 && ps2::gs::g_present_aspect==1 && !ps2::gs::g_present_movie);
        assert(ps2::gs::queue::messages.empty());
        assert(source::seals==2 && source::begins==2);
    } else if(scenario=="register-writes") {
        using namespace ps2::gs;
        // Ordinary SDK acknowledgements are not a reset or a renderer event.
        g_csr=0x13;g_finish_pending=1;
        write_privileged(0x1000,2);
        assert(g_csr==0x13 && g_finish_pending==0 && soft_resets==0);
        write_privileged(0x1000,0x12);
        assert(g_csr==1 && soft_resets==0);
        write_privileged(0x1010,0x100);
        assert(g_imr==0x100 && ps2::hw::interrupts.empty());
        write_privileged(0x1010,0x200);
        assert(g_imr==0x200 && ps2::hw::interrupts==std::vector<unsigned>{0});
        write_privileged(0x1080,0x1234567887654321ull);
        assert(g_siglblid==0x1234567887654321ull);
        write_privileged(0x0070,7);write_privileged(0x0070,7);
        assert(g_dispfb[0]==7 && ps2::kernel::pictures==1);
        write_privileged(0x1000,0x200);
        assert(g_csr==0x551B4000ull && soft_resets==1);
    } else if(scenario=="missing-frame") {
        bind();
        stamp(1,DisplayAspect::hor_plus_16_9,0,0,1);submit(1,2,true);
        source::observed={};submit(2,1,false);
        stamp(3,DisplayAspect::hor_plus_16_9);submit(3,1,false);
        stamp(4,DisplayAspect::hor_plus_16_9,1);submit(4,2,true);
    } else if(scenario=="timeline-rewind") {
        bind();
        stamp(99,DisplayAspect::native_4_3,0,2);
        ps2::current_frame=99;ps2::gs::post_present();
        assert(ps2::gs::queue::messages.back().source.epoch==0);
        source::session().movie_packet();
        assert(ps2::gs::reset_source_timeline(1)==1 && source::opened_frame==1);
        stamp(1,DisplayAspect::hor_plus_16_9); // no prior 4:3 movie in this timeline
        ps2::current_frame=1;ps2::gs::post_present();
        assert(ps2::gs::queue::messages.back().aspect==2);
        assert(ps2::gs::queue::messages.back().source.epoch==1);
        assert(ps2::gs::queue::messages.front().source.epoch==0);
        assert(ps2::gs::reset_source_timeline(1)==2);
        ps2::gs::stamp_direct_present();
        assert(ps2::gs::present_pointer_source()==ps2::native_pointer_source(2,1));
    } else if(scenario=="frame-open-failure") {
        bind();stamp(1,DisplayAspect::hor_plus_16_9,0,0,1);source::accept_begin=false;
        bool threw=false;
        try{ps2::gs::submit_source_aspect(1);}catch(const std::runtime_error &){threw=true;}
        assert(threw && ps2::pointer_submissions.empty());
    } else {assert(false);}
    std::puts("native source presentation PASS");
}
