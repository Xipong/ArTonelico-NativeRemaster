// Executes byte-preserved production GPU presentation functions. WGPU/submit are
// controlled boundaries: this is ownership/error coverage, not GPU performance.
#include "presentation.hpp"
#include "ps2/native_video.hpp"
#include "ps2/at1_tail_trace.hpp"
#include "at1_window_ui.hpp"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <thread>
#include <vector>
#include <string>
#include <array>
namespace ps2 {
struct { bool widescreen=false; } g_options;
std::uint32_t look_options=17;
std::uint32_t video_options() { return look_options; }
std::uint64_t ee_frame=1234;
std::uint64_t frame_count() { return ee_frame; }
std::vector<std::pair<std::uint64_t,bool>> acks;
void native_pointer_presented(std::uint64_t frame,bool success) { acks.emplace_back(frame,success); }
void native_pointer_presented(std::uint64_t frame,bool success,bool) { native_pointer_presented(frame,success); }
namespace hitch {
bool on(){return false;}
void enter_present_stage(const char*){}
double threshold_ms(){return 100;}
struct Times {double f,a,s,p;};
Times& picture_times(){static Times result{};return result;}
}
}
namespace ps2::gs::gpu {
using namespace ps2;
using WGPUTexture=void*;
using WGPUTextureView=void*;
using WGPUBindGroup=void*;
enum WGPUPresentMode {WGPUPresentMode_Undefined,WGPUPresentMode_Fifo,WGPUPresentMode_Mailbox,
    WGPUPresentMode_Immediate,WGPUPresentMode_FifoRelaxed};
struct WGPUSurfaceCapabilities {const WGPUPresentMode* presentModes; std::size_t presentModeCount;};
enum WGPUStatus {WGPUStatus_Success,WGPUStatus_Error};
enum WGPUSurfaceGetCurrentTextureStatus {WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal,
    WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal,WGPUSurfaceGetCurrentTextureStatus_Timeout};
struct WGPUSurfaceTexture {WGPUTexture texture; WGPUSurfaceGetCurrentTextureStatus status;};
#define WGPU_SURFACE_TEXTURE_INIT {}
struct DisplaySource {std::uint32_t width=640,height=448;bool halved=true;};
bool device_lost=false,async=false,view_ok=true,present_ok=true,acquire_ok=true,texture_ok=true;
const char *g_shader_backend="dx12";
void* g_surface=reinterpret_cast<void*>(1);
void* g_device=nullptr;
struct CaptureFixture {
    bool enabled=false;
    std::vector<std::uint64_t> requests;
    std::vector<std::pair<std::uint64_t,bool>> completed;
    std::uint64_t pending_frame=0;
    std::uint64_t last_source=0;
    bool armed() const { return enabled; }
    bool requested(std::uint64_t frame) const {
        return enabled && std::find(requests.begin(),requests.end(),frame)!=requests.end();
    }
    void discard(std::uint64_t frame,const char*) { std::erase(requests,frame); }
    void discard_before(std::uint64_t frame) { std::erase_if(requests,[&](auto item){return item<frame;}); }
    void discard_all(const char*) { requests.clear(); }
    void observe_source(std::uint64_t frame) {
        if(requests.empty()||!frame)return;
        if(last_source&&frame<last_source)discard_all("source clock rewound");
        last_source=frame;discard_before(frame);
    }
    bool pending() const { return pending_frame!=0; }
    void complete(void*,bool success) {
        if(!pending_frame)std::abort();
        completed.emplace_back(pending_frame,success);
        if(success)discard(pending_frame,"saved");
        pending_frame=0;
    }
} g_present_capture;
std::atomic<bool> g_device_lost{false};
namespace at1_scene_provenance { std::atomic<std::uint64_t> minimum_serial{50}; }
struct { bool on=false; } g_overlay;
struct { void reset() {} } g_hud_builder;
// The GPU fence owner and exact nonblocking admission are exercised by
// test_gpu_upload_batch.py and test_gpu_idle_present.py, respectively.
struct {
    unsigned size=0;
    void admit(const char *, std::uint64_t) {}
    bool try_spare() const {return size==0;}
} g_live_submissions;
struct LiveStep { enum Phase { acquire, present }; Phase phase; const char *route; std::uint64_t frame, commands; unsigned queued; ~LiveStep() {} };
std::uint32_t g_surface_width=1920,g_surface_height=1080,g_scale=1;
int g_render_percent=0;
std::uint32_t g_field=0,g_last_width=0,g_last_height=0;
bool g_have_previous=false;
unsigned computes=0,submits=0,acquires=0,native_presents=0,reconfigures=0;
std::uint32_t field_base(std::uint32_t field){return 1024+(field&1)*512;}
void require_live_device(){if(device_lost)throw std::runtime_error("device lost");}
bool pending_guest_batch=false, invalidate_midpoint_at_acquire=false;
void flush_all(){pending_guest_batch=false;}
std::uint32_t display_params(const DisplaySource&,std::uint32_t){return 0;}
void push_display(const DisplaySource&,std::uint32_t){++computes;}
void report_raster(const DisplaySource&,native_video::Rect){}
constexpr std::uint32_t kBlitScene=0x40000000u;
constexpr std::uint32_t kBlitTexture=0x20000000u;
bool g_pc_scene=false;
int g_dense_effect=0, g_dense_classic=0;
struct { void reset() {} } g_dense_effect_pool, g_dense_classic_to_seal;
struct { void clear() {} } g_native_effect_paints;
std::array<int,2> g_fmv_banks{};
struct { WGPUBindGroup group=nullptr; } g_fmv_seal;
int g_raster_seal=0; // production color proof is exercised by the FMV GPU fixture
void retire_scene_texture() {} // this fixture controls the seal; native ownership is covered on Vulkan
namespace hw { void scene_reset(){} }
bool scene_ready=false, scene_requires_non_movie=false;
bool seal_pc_scene(const DisplaySource&,native_video::Rect,std::uint32_t (&blit)[8],std::uint64_t,bool non_movie_source,bool &target_wide,bool){
    if (!scene_ready || (scene_requires_non_movie && !non_movie_source)) return false;
    blit[0]=target_wide?3200:2400;blit[1]=1800;blit[2]=0;blit[3]=blit[0];blit[4]=0;blit[7]|=kBlitScene;
    return true;
}
void configure_surface(){++reconfigures;}
struct PresentLog {
    using Clock=std::chrono::steady_clock;
    bool on=false;double flush=0,acquire=0,submit=0,present=0;Clock::time_point mark{};
    void lap(double&){}void picture(){}
};
constexpr double kSlowMs=500;
struct FakeStatus {unsigned status=0;bool hit(){return false;}};
bool note_acquire(unsigned status,double){return status==WGPUSurfaceGetCurrentTextureStatus_Timeout;}
namespace wt {enum{kAcquire,kPresent,kPipelines};struct Scope{explicit Scope(int){}};}
constexpr int kPipelines=1;
const char* kEntryPoints[]={"display"};
struct HitchWork {unsigned submits=0;double arena_bytes=0;unsigned commands[1]={};std::uint64_t groups[1]={};};
HitchWork g_hitch_now{},g_hitch_before[3]{};
void wgpuSurfaceGetCurrentTexture(void*,WGPUSurfaceTexture* texture){
    if(invalidate_midpoint_at_acquire) ++at1_scene_provenance::minimum_serial;
    ++acquires;texture->status=acquire_ok?WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal:WGPUSurfaceGetCurrentTextureStatus_Timeout;
    texture->texture=acquire_ok&&texture_ok?reinterpret_cast<void*>(2):nullptr;
}
void wgpuTextureRelease(void*){}
void wgpuTextureViewRelease(void*){}
void wgpuBindGroupRelease(WGPUBindGroup){}
WGPUTextureView wgpuTextureCreateView(void*,void*){return view_ok?reinterpret_cast<void*>(3):nullptr;}
WGPUStatus wgpuSurfacePresent(void*){++native_presents;return present_ok?WGPUStatus_Success:WGPUStatus_Error;}
namespace post {
int worker_mode=2;
int mode(){return worker_mode;}
std::uint32_t g_blit[8]={};bool g_blit_pending=false,g_presented_async=false;
WGPUTexture g_present_texture=nullptr;
struct {bool busy=false;std::uint64_t frame=0;std::array<std::uint32_t,8> blit{};bool source_viewport_matches=true;} job;
bool try_idle() {return !job.busy;}
void drain();
}
void submit(WGPUTextureView view=nullptr,std::uint64_t frame=0);
void submit_retained_picture(WGPUTextureView view,std::uint64_t frame);
struct WindowLayer {at1::window_ui::Packet packet;};
at1::window_ui::Pictures<WindowLayer> g_window_pictures;
std::array<at1::window_ui::PresentTicket,2> g_encoded_window_receipts{};
struct { bool configured=false; } g_bench;
struct TerminalPresentFailure {};
bool can_post(){return async;}
#include "gpu_presentation_slice.hpp"
namespace post {
void drain(){
    if(!job.busy)return;
    // Deterministic completion of a native async attempt, never enqueue success.
    const auto status=wgpuSurfacePresent(g_surface);
    job.busy=false;
    require_presented(status,"controlled-worker",job.frame);
    acknowledge_present(job.frame,true,{},job.source_viewport_matches);
    if(g_present_capture.pending())g_present_capture.complete(g_device,true);
}
}
void submit(WGPUTextureView view,std::uint64_t frame){
    if(pending_guest_batch)throw std::runtime_error("submit retired arena while GS batch still referenced it");
    submit_retained_picture(view,frame);
}
void submit_retained_picture(WGPUTextureView view,std::uint64_t frame){
    ++submits;post::g_presented_async=false;
    if(view&&g_present_capture.requested(g_picture.capture_frame))g_present_capture.pending_frame=g_picture.capture_frame;
    if(view)g_midpoint_encoded_plain=!g_picture.pc_scene&&!g_overlay.on;
    if(view&&async&&post::g_present_texture){
        post::job.busy=true;post::job.frame=frame;
        post::job.source_viewport_matches=g_picture.source_viewport_matches;
        std::copy(post::g_blit,post::g_blit+8,post::job.blit.begin());post::g_presented_async=true;
    }
    post::g_blit_pending=false;
}
}
int main(){
    using namespace ps2;using namespace ps2::gs::gpu;
    namespace hp=host_presentation;
    unsigned checks=0;
    auto check=[&](bool ok,const char* name){if(!ok)throw std::runtime_error(name);++checks;};
    try{
        DisplaySource src;hp::boundary.configure(0);
        constexpr WGPUPresentMode fallback_modes[]={WGPUPresentMode_FifoRelaxed,WGPUPresentMode_Immediate,WGPUPresentMode_Fifo};
        constexpr WGPUPresentMode mailbox_modes[]={WGPUPresentMode_Fifo,WGPUPresentMode_Mailbox};
        const WGPUSurfaceCapabilities fallback{fallback_modes,3},mailbox{mailbox_modes,2},only_tearing{fallback_modes,2};
        check(choose_surface_mode(fallback,0,true)==WGPUPresentMode_Fifo,"Auto does not select a tearing mode when FIFO is available");
        check(choose_surface_mode(mailbox,0,false)==WGPUPresentMode_Mailbox,"Auto prefers offered Mailbox on live selection too");
        check(choose_surface_mode(fallback,3,false)==WGPUPresentMode_Immediate&&
              choose_surface_mode(fallback,4,false)==WGPUPresentMode_FifoRelaxed,"explicit supported requests are honored");
        check(choose_surface_mode(fallback,2,true)==WGPUPresentMode_Fifo&&
              choose_surface_mode(fallback,2,false)==WGPUPresentMode_Undefined,"boot/rollback fallback is distinct from new unsupported preview");
        check(choose_surface_mode(only_tearing,0,true)==WGPUPresentMode_Undefined,"Auto refuses a surface without a tear-free mode");
        set_scheduled_presentation(true);
        const auto baseline=hp::boundary.snapshot();
        check(present(src,101,0)&&computes==1&&submits==1&&acquires==0&&acks.empty(),"source ingest computes/submits without native attempt or early ACK");
        check(scheduled_picture_available()&&g_field==1&&!g_picture.blit[4],"retained fields and first deinterlace state");
        check(scheduled_picture_needs_present(),"new retained source has priority while the queue is busy");
        present(src,102,0);
        check(acks==decltype(acks){{101,false}}&&g_picture.blit[4]==1,"unseen supersession retires only old token and advances source history");
        check(hp::boundary.snapshot().failed==baseline.failed,"supersession is not native presentation failure");
        g_options.widescreen=true;look_options=33;
        pending_guest_batch=true; // timer can interrupt recording the next source picture
        check(present_again()&&acks.back()==std::make_pair(std::uint64_t(102),true),"native success consumes exact retained source token");
        check(!scheduled_picture_needs_present(),"only a known successful source is a deferrable repeat");
        check(pending_guest_batch,"retained presentation flushed the next source's guest batch");
        check(post::g_blit[5]==1440&&post::g_blit[6]==1080&&post::g_blit[7]==33 && g_picture.blit[7]==17,"repeat keeps source DAR but applies live host look without altering source tuple");
        const auto old_fields=g_field;const auto old_computes=computes;
        present_again();present_again();
        check(acks.size()==2&&g_field==old_fields&&computes==old_computes,"repeats have no synthetic ACK/field/compute advance");
        hp::boundary.configure(1);present_again();present(src,103,1);
        const auto before_cap=hp::boundary.snapshot();const auto old_acquires=acquires;
        check(!present_again()&&acquires==old_acquires&&g_pending_present_frame==103,"closed native slot retains new source without acquiring");
        check(hp::boundary.snapshot().failed==before_cap.failed,"capped attempt is not completed/failed native present");
        hp::boundary.configure(0);present_again();
        check(acks.back()==std::make_pair(std::uint64_t(103),true)&&post::g_blit[5]==1440&&!g_picture.source_viewport_matches,
              "live cap rearm preserves canonical 4:3 fallback and its source geometry verdict");
        for(int error=0;error<3;++error){
            present(src,200+error,0);auto count=acks.size();auto snap=hp::boundary.snapshot();
            acquire_ok=error!=0;texture_ok=error!=1;view_ok=error!=2;
            check(!present_again(),"acquire/null texture/view failures report false");
            check(scheduled_picture_needs_present(),"failed first attempt remains urgent without a live ACK token");
            check(acks.size()==count+1&&acks.back()==std::make_pair(std::uint64_t(200+error),false),"failed native attempt retires exact source once");
            check(hp::boundary.snapshot().failed==snap.failed+1&&hp::boundary.snapshot().presents==snap.presents,"each native failure counted once without fabricated FPS");
            acquire_ok=texture_ok=view_ok=present_ok=true;
            present_again();check(acks.size()==count+1,"successful repeat cannot resurrect failed source token");
            check(!scheduled_picture_needs_present(),"successful retry makes the retained picture deferrable");
        }
        async=true;present(src,301,0);auto snap=hp::boundary.snapshot();auto count=acks.size();
        check(!present_again()&&post::job.busy&&acks.size()==count&&hp::boundary.snapshot().presents==snap.presents,"async enqueue is not native completion");
        check(scheduled_picture_needs_present(),"async enqueue alone does not make a repeat deferrable");
        const auto sealed=post::job.blit;
        present(src,302,1);
        check(!post::job.busy&&acks.back()==std::make_pair(std::uint64_t(301),true)&&post::job.blit==sealed,"next source drains immutable async frame/blit before field reuse");
        present_again();
        // The completion sees the actual outcome at drain, not enqueue time.
        bool terminal=false;present_ok=false;
        try { suspend_presentation(); } catch (const TerminalPresentFailure&) { terminal=true; }
        present_ok=true;
        check(terminal&&acks.back()==std::make_pair(std::uint64_t(302),false)&&hp::boundary.snapshot().failed==snap.failed+1,"terminal async native failure accurately retires its own token");
        async=false;present(src,303,0);snap=hp::boundary.snapshot();suspend_presentation();
        check(acks.back()==std::make_pair(std::uint64_t(303),false)&&scheduled_picture_available()&&hp::boundary.snapshot().failed==snap.failed,"hidden suspension retires token but preserves repeat pixels without fake native failure");
        count=acks.size();present_again();check(acks.size()==count,"restore repeats never resurrect hidden token");
        present(src,304,0);reset_presentation();
        check(!scheduled_picture_available()&&!g_have_previous&&g_field==0&&acks.back()==std::make_pair(std::uint64_t(304),false),"reset/load invalidate ownership and field history");
        present(src,305,0);set_scheduled_presentation(false);
        check(!scheduled_picture_available()&&acks.back()==std::make_pair(std::uint64_t(305),false),"shutdown/mode disable retires retained token");
        const auto before_legacy=native_presents;present(src,306,0);
        check(native_presents==before_legacy+1&&acks.back()==std::make_pair(std::uint64_t(306),true),"default legacy route still presents source synchronously");
        set_scheduled_presentation(true);present(src,400,0);g_device_lost=true;
        check(!scheduled_picture_available(),"device loss refuses retained replay");
        fail_lost_presentation();
        check(acks.back()==std::make_pair(std::uint64_t(400),false),"device loss retires pending source");g_device_lost=false;
        start_present(401);snap=hp::boundary.snapshot();fail_lost_presentation();fail_lost_presentation();
        check(acks.back()==std::make_pair(std::uint64_t(401),false)&&hp::boundary.snapshot().failed==snap.failed+1,"terminal inflight failure counts once");
        reset_presentation();
        present(src,501,0);count=acks.size();present(src,501,0);
        check(acks.size()==count&&g_pending_present_frame==501&&g_picture.frame==501,"same source frame staging does not prematurely retire its token");
        present_again();count=acks.size();present(src,501,0);present_again();
        check(acks.size()==count,"same completed source frame cannot be ACKed a second time");
        reset_presentation();auto surface=g_surface;g_surface=nullptr;count=acks.size();snap=hp::boundary.snapshot();
        check(!present(src,502,0)&&acks.size()==count&&hp::boundary.snapshot().failed==snap.failed,"unhandled surface fallback keeps source ACK ownership with caller");g_surface=surface;
        set_scheduled_presentation(false);hp::boundary.configure(1);present(src,503,0);snap=hp::boundary.snapshot();present(src,504,0);
        check(acks.back()==std::make_pair(std::uint64_t(504),false)&&hp::boundary.snapshot().failed==snap.failed,"legacy cap retirement is not native error");
        start_present(505);snap=hp::boundary.snapshot();count=acks.size();fail_lost_presentation();acknowledge_present(505,true);
        check(acks.size()==count+1&&hp::boundary.snapshot().presents==snap.presents&&hp::boundary.snapshot().failed==snap.failed+1,"late completion cannot double-ACK terminal device loss");
        hp::boundary.configure(0);set_scheduled_presentation(true);
        g_render_percent=100;g_scale=4;g_surface_width=2560;g_surface_height=1440;look_options=0;
        g_present_capture.enabled=true;
        present(src,601,1);
        check(g_picture.blit[0]==2560&&g_picture.blit[1]==1792&&g_picture.blit[5]==1920&&g_picture.blit[6]==1440&&g_picture.blit[7]==0x80000000u&&
              !g_picture.widescreen&&!g_picture.source_viewport_matches,
              "canonical source seals 4:3 fallback geometry and high-resolution resolve options");
        const auto held_field=g_field;g_surface_width=3440;g_surface_height=1800;look_options=3;
        check(present_again()&&post::g_blit[0]==2560&&post::g_blit[1]==1792&&post::g_blit[5]==2400&&post::g_blit[6]==1800&&
              post::g_blit[7]==0x80000003u&&g_picture.blit[7]==0x80000000u&&g_field==held_field,
              "resize/looks change output resolve without rerasterizing or advancing held field");
        check(g_picture.capture_frame==601,"scheduled capture keeps the queued source frame across redraws");
        g_pc_scene=scene_ready=true;
        present(src,602,1);
        const auto pc_field=g_field;
        scene_ready=false; // next source's unowned candidate is not part of the retained picture
        check(g_picture.pc_scene&&g_picture.widescreen&&g_picture.source_viewport_matches&&present_again()&&post::g_blit[1]==1800&&post::g_blit[4]==0&&
              (post::g_blit[7]&kBlitScene)&&g_field==pc_field,"repeat keeps the sealed PC source and never uses another field");
        present(src,603,1);
        check(!g_picture.pc_scene&&g_picture.blit[1]==1792&&!(g_picture.blit[7]&kBlitScene),"unowned next source replaces the PC picture with canonical GS scanout");
        scene_ready=scene_requires_non_movie=true;
        g_options.widescreen=true;
        present(src,604,-1);
        check(!g_picture.pc_scene,"inherited host widescreen is not a non-movie source decision");
        present(src,605,0);
        check(!g_picture.pc_scene,"4:3 source decision cannot promote sprite-only picture");
        g_options.widescreen=false;
        present(src,606,1);
        check(g_picture.pc_scene && (g_picture.blit[7]&kBlitScene),"queued widescreen source promotes independently of host aspect");
        scene_ready=scene_requires_non_movie=false;
        set_scheduled_presentation(false);count=acks.size();
        present(src,0,1);
        check(g_picture.capture_frame==ee_frame&&acks.size()==count,"inline capture stamps EE vblank without minting a pointer ACK");
        ++ee_frame;
        check(present_again()&&g_picture.capture_frame==ee_frame-1&&acks.size()==count,"inline redraw keeps its sealed capture provenance");

        set_scheduled_presentation(true);
        g_present_capture.requests={801,802,804};
        hp::boundary.configure(1);hp::boundary.begin();
        present(src,801,0);count=acks.size();
        const auto capture_acquires=acquires, capture_computes=computes;
        ee_frame+=17;
        check(capture_source_pending()&&g_picture.capture_frame==801&&g_pending_present_frame==801,
              "requested source stays owned independently of the advancing EE clock");
        check(!present_again()&&capture_source_pending()&&acquires==capture_acquires&&computes==capture_computes,
              "capture hold respects a closed ordinary cap without acquire, source update or synthetic ACK");
        hp::boundary.configure(1000);hp::boundary.begin(hp::Clock::now()-std::chrono::milliseconds(2));
        check(present_again()&&!capture_source_pending()&&acks.size()==count+1&&acks.back()==std::make_pair(std::uint64_t(801),true)&&
              g_present_capture.completed.back()==std::make_pair(std::uint64_t(801),true),
              "normal deadline presents and captures the exact held source once");
        hp::boundary.configure(0);async=true;present(src,802,0);count=acks.size();
        check(!present_again()&&post::job.busy&&g_present_capture.pending()&&acks.size()==count,
              "queued async capture is not reported as a completed native presentation");
        ee_frame+=50;
        check(!capture_source_pending()&&!post::job.busy&&acks.size()==count+1&&
              g_present_capture.completed.back()==std::make_pair(std::uint64_t(802),true),
              "barrier drains async capture before releasing its exact source fields");
        async=false;present(src,804,0);count=acks.size();acquire_ok=false;
        check(!present_again()&&capture_source_pending()&&acks.size()==count+1&&acks.back()==std::make_pair(std::uint64_t(804),false),
              "failed native acquire keeps bounded capture retry but retires original input token");
        acquire_ok=true;count=acks.size();
        check(present_again()&&!capture_source_pending()&&acks.size()==count&&
              g_present_capture.completed.back()==std::make_pair(std::uint64_t(804),true),
              "capture retry uses retained pixels without resurrecting the already retired ACK");
        g_present_capture.requests={805,806};present(src,805,0);
        g_picture.capture_deadline=hp::Clock::now()-std::chrono::milliseconds(1);
        const auto timeout_acquires=acquires;snap=hp::boundary.snapshot();
        check(!capture_source_pending()&&!g_present_capture.requested(805)&&acquires==timeout_acquires&&
              hp::boundary.snapshot().failed==snap.failed,
              "bounded capture timeout resumes source work without a native attempt or false failure");
        present(src,806,0);check(capture_source_pending(),"second requested source owns its own hold");
        suspend_presentation();count=acks.size();
        check(!capture_source_pending()&&!g_present_capture.requested(806)&&present_again()&&acks.size()==count,
              "suspension cancels capture and restore cannot resurrect its source token");
        g_present_capture.requests={807,900};present(src,807,0);reset_presentation();
        check(!capture_source_pending()&&!g_present_capture.requested(807)&&g_present_capture.requested(900),
              "GS reset cancels current pixels while future source-frame requests remain valid");
        present(src,800,0);
        check(g_present_capture.requests.empty(),"source clock rewind cancels requests from the previous source epoch");
        g_present_capture.requests={808};present(src,808,0);g_surface_width=0;
        check(!capture_source_pending()&&!g_present_capture.requested(808),"unavailable drawable cancels capture without blocking");
        g_surface_width=3440;
        g_present_capture.requests={9999};set_scheduled_presentation(false);
        check(g_present_capture.requests.empty(),"shutdown does not wait for requested frames never produced");
        g_present_capture.enabled=false;
        set_scheduled_presentation(true);g_midpoint_repeat_enabled=true;
        src.halved=false; // admitted private scanout must have no field blending
        const auto arm_midpoint=[&](std::uint64_t earlier) {
            present(src,earlier,0); present_again();
            present(src,earlier+1,0);
            g_owned_midpoint={reinterpret_cast<WGPUBindGroup>(4),earlier,at1_scene_provenance::minimum_serial.load(),
                              g_surface_width,g_surface_height};
        };
        arm_midpoint(700);count=acks.size();
        const auto midpoint_field=g_field;
        check(present_again()&&post::g_blit[2]==0&&post::g_blit[3]==0&&g_field==midpoint_field&&acks.size()==count&&g_pending_present_frame==701,
              "an admitted midpoint uses its zero-based private binding and leaves the later original pending");
        check(present_again()&&post::g_blit[2]==g_picture.blit[2]&&post::g_blit[3]==g_picture.blit[3]&&!g_owned_midpoint.group&&
              acks.back()==std::make_pair(std::uint64_t(701),true)&&acks.size()==count+1,"next deadline shows and ACKs the later original only once");
        arm_midpoint(702);count=acks.size();acquire_ok=false;
        check(!present_again()&&g_pending_present_frame==703&&acks.size()==count&&!g_owned_midpoint.group,
              "midpoint acquire failure neither consumes the original nor retries the midpoint");
        acquire_ok=true;
        check(present_again()&&acks.back()==std::make_pair(std::uint64_t(703),true),"original is presented after midpoint failure");
        arm_midpoint(704);invalidate_midpoint_at_acquire=true;
        check(present_again()&&post::g_blit[2]==g_picture.blit[2]&&acks.back()==std::make_pair(std::uint64_t(705),true),
              "midpoint whose ownership changes during acquire falls back on the same image");
        reset_presentation();g_midpoint_repeat_enabled=false;invalidate_midpoint_at_acquire=false;
        // Repeat grace belongs to the visible retained picture, independently
        // of whether this backend/worker can fuse the source with its first blit.
        hp::boundary.configure(0);async=false;
        const std::array unfused_routes{std::pair{"vulkan",2},std::pair{"metal",2},
                                       std::pair{"dx12",0},std::pair{"dx12",1}};
        std::uint64_t unfused_frame=800;
        for(const auto &[backend,worker]:unfused_routes) {
            reset_presentation();g_shader_backend=backend;post::worker_mode=worker;
            set_scheduled_surface_visible(true);
            check(g_scheduled_window_visible&&!g_scheduled_surface_visible,"visible unfused route keeps its actual window state");
            const auto sealed_at=hp::Clock::now();
            check(present(src,++unfused_frame,0)&&g_picture.repeat_after>=sealed_at+std::chrono::milliseconds(34),
                  "every visible backend reserves idle grace without source fusion");
            // Pin the clock after proving the real seal initialized it. No
            // timing assertion depends on how quickly the fixture is scheduled.
            g_picture.repeat_after=hp::Clock::now()+std::chrono::seconds(10);
            check(scheduled_picture_needs_present(),"idle grace never delays a new source");
            const auto first_attempt=acquires;
            acquire_ok=false;
            check(!present_scheduled_picture(false,false)&&acquires==first_attempt+1&&scheduled_picture_needs_present(),
                  "unfused first attempt bypasses grace and failed acquire stays urgent");
            acquire_ok=true;
            check(present_scheduled_picture(false,false)&&acquires==first_attempt+2&&!scheduled_picture_needs_present(),
                  "unfused acquire retry bypasses grace");
            check(!present_scheduled_picture(true,false)&&acquires==first_attempt+2,
                  "successful unfused source does not spend a slot on an immediate idle duplicate");
            check(present_scheduled_picture(false,true)&&acquires==first_attempt+3,
                  "explicit unfused redraw bypasses idle grace");
            g_picture.repeat_after=hp::Clock::now()-std::chrono::microseconds(1);
            check(present_scheduled_picture(true,false)&&acquires==first_attempt+4,
                  "unfused idle duplicate resumes after grace");
            g_midpoint_repeat_enabled=true;
            check(present(src,++unfused_frame,0)&&g_picture.repeat_after==hp::Clock::time_point{},
                  "midpoint cadence has no idle grace on unfused backends");
            g_midpoint_repeat_enabled=false;set_scheduled_surface_visible(false);
            check(present(src,++unfused_frame,0)&&g_picture.repeat_after==hp::Clock::time_point{},
                  "hidden window does not arm repeat grace");
        }
        reset_presentation();g_shader_backend="dx12";post::worker_mode=2;
        set_scheduled_surface_visible(true);
        g_scheduled_surface_visible=true;async=true;
        const auto before_fused=acquires;
        count=acks.size();
        check(present(src,901,0)&&post::job.busy&&post::job.frame==901&&acquires==before_fused+1&&acks.size()==count,
              "visible DX12 source hands off one scene-and-blit job with its own token");
        check(!present_again()&&post::job.busy&&acquires==before_fused+1&&acks.size()==count,
              "timer never drains or reacquires an in-flight fused source");
        post::drain();
        check(acks.size()==count+1&&acks.back()==std::make_pair(std::uint64_t(901),true)&&!scheduled_picture_needs_present(),
              "fused job retires its source only after actual completion");
        g_picture.repeat_after=hp::Clock::now()+std::chrono::seconds(1);
        check(!scheduled_repeat_due(),"an unchanged fresh source does not need an idle duplicate yet");
        check(!present_scheduled_picture(true,false)&&acquires==before_fused+1,
              "a timer decision made before worker ACK must not reacquire the now-shown source");
        g_picture.repeat_after=hp::Clock::now()-std::chrono::microseconds(1);
        check(scheduled_repeat_due(),"long-idle duplicates are still available");
        hp::boundary.configure(1);hp::boundary.begin();count=acks.size();
        check(present(src,902,0)&&g_pending_present_frame==902&&acquires==before_fused+1&&acks.size()==count,
              "closed fused deadline submits the source without acquiring or consuming its token");
        hp::boundary.configure(0);g_present_capture.enabled=true;g_present_capture.requests={903};
        check(present(src,903,0)&&post::job.busy&&post::job.frame==903&&acquires==before_fused+2&&g_present_capture.pending(),
              "an open fused slot records an exact capture with its source, not a repeat");
        check(!capture_source_pending()&&g_present_capture.completed.back()==std::make_pair(std::uint64_t(903),true),
              "capture barrier releases the fused source only after successful presentation and capture");
        suspend_presentation();g_present_capture.enabled=false;g_scheduled_surface_visible=false;
        check(present(src,904,0)&&acquires==before_fused+2&&g_pending_present_frame==904,
              "hidden surface ingests without native acquire");
        const DisplaySource progressive=src;
        src.halved=true;
        present(src,905,0);
        check(!g_picture.blit[4],"first field must not blend an equal-size progressive fallback");
        present(src,906,0);
        check(g_picture.blit[4]==1,"adjacent fields of the same dimensions still blend");
        present(src,906,0);
        check(!g_picture.blit[4],"resubmitting the same source is not a new adjacent field");
        present(src,908,0);
        check(!g_picture.blit[4],"field history must not span an unproduced source");
        present(progressive,909,0);
        present(src,910,0);
        check(!g_picture.blit[4],"intervening progressive source ends field history");
        g_scheduled_surface_visible=true; hp::boundary.configure(0);
        check(present(progressive,911,0)&&post::job.busy&&scheduled_picture_needs_present(),
              "timer sees a queued source as urgent before its native completion");
        g_scheduled_surface_visible=false; // render policy can stop fusing before the job completes
        g_picture.repeat_after=hp::Clock::now()+std::chrono::seconds(1);
        const auto handed_off=acquires;
        check(!present_scheduled_picture(false,false)&&!post::job.busy&&acquires==handed_off&&
              acks.back()==std::make_pair(std::uint64_t(911),true),
              "the handoff can satisfy a timer request without consuming a second drawable");

        reset_presentation(); async=false; g_scheduled_surface_visible=true;
        count=acks.size();
        const auto before_early_acquires=acquires, before_early_submits=submits;
        hp::source_edge.defer(912);
        check(present(progressive,912,0)&&submits==before_early_submits+1&&g_pending_present_frame==912,
              "an early source submits its scene without taking the admission token");
        check(!scheduled_picture_available()&&!present_scheduled_picture(true,true)&&!present_again()&&
              acquires==before_early_acquires&&acks.size()==count,
              "even explicit redraw cannot acquire a future source early");
        check(!hp::source_edge.release(911)&&!scheduled_picture_available()&&hp::source_edge.eligible(0),
              "wrong source and synthetic redraw cannot release the source edge");
        check(hp::source_edge.release(912)&&scheduled_picture_available()&&scheduled_picture_needs_present(),
              "the clock edge grants only the exact retained source");
        check(present_scheduled_picture(false,false)&&acquires==before_early_acquires+1&&acks.size()==count+1&&
              acks.back()==std::make_pair(std::uint64_t(912),true),
              "the retained picture is acknowledged exactly once after native success");
        check(!hp::source_edge.release(912)&&!present_scheduled_picture(false,false)&&acks.size()==count+1,
              "a repeated edge is not another presentation or successful ACK");
        hp::source_edge.defer(913);
        present(progressive,913,0);suspend_presentation();
        check(acks.back()==std::make_pair(std::uint64_t(913),false)&&hp::source_edge.release(913),
              "hiding an early source retires its own token without confusing the release edge");
        const auto before_redraw=acks.size();
        check(present_again()&&acks.size()==before_redraw,"restoring can redraw but cannot resurrect a superseded token");
        std::printf("{\"passed\":%u,\"native_boundary\":\"controlled\"}\n",checks);
        return 0;
    }catch(const std::exception& error){std::fprintf(stderr,"after %u checks: %s\n",checks,error.what());return 1;}
}
