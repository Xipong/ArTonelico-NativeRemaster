#include "at1_scene_provenance.hpp"
#include "at1_scene_capture.hpp"
#include "at1_scene_epoch.hpp"
#include "at1_field_camera.hpp"
#include "at1_q38_source.hpp"
#include "sprite_texture_bounds.hpp"
#include "gpu.hpp"
#include "ps2/at1_tail_trace.hpp"
#include "hwdraw.hpp"
#include "scene_motion_output.hpp"
#include "scene_motion_witness.hpp"
#include "native_image_binding.hpp"
#include "at1_tim2_transfer.hpp"
#include "at1_display_resources.hpp"
#include "at1_native_capture.hpp"
#include "ps2/state.hpp"
#include "overlay.hpp"
#include "setup.hpp"
#include "native_shape_buffer.hpp"
#include "at1_hd_textures.hpp"
#include "at1_battle_materials.hpp"
#include "at1_battle_numbers.hpp"
#include "at1_hud_canvas.hpp"
#include "at1_encounter_hud_carry.hpp"
#include "at1_hud_bridge.hpp"
#include "at1_battle_text.hpp"
#include "at1_battle_glyphs.hpp"
#include "at1_native_ui_bridge.hpp"
#include "replacement_stream.hpp"
#include "ps2/hitch.hpp"
#include "ps2/terminal_log.hpp"
#include "ps2/os.hpp"
#include "ps2/system.hpp"
#include "ps2/video.hpp"
#include "ps2/native_video.hpp"
#include "ps2/native_pointer.hpp"
#include "../../../../host/desktop_pointer.hpp"
#include "../../../../host/presentation.hpp"

#include <at1/hal.h>
#include "present_capture.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cctype>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <filesystem>
#include <limits>
#include <numeric>
#include <memory>
#include <mutex>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <future>
#include <type_traits>
#include <unordered_map>
#ifdef __linux__
#include <pthread.h>
#endif

#include "trusted.hpp"

extern const char kNativeCanvasShader[];
extern const char kBlitShader[];
extern const char kWindowUiShader[];

namespace ps2::gs::gpu {
using GifWork = ps2::hitch::GifWork;
namespace hse = ::ps2::at1_scene_capture::hse_gif;

namespace {

namespace encounter=at1::encounter_hud_carry;
struct WindowLayer;
struct WindowPicture {
    at1::ui_coordinates::DisplayMetrics display{};
    std::array<std::shared_ptr<const WindowLayer>,2> layers{}; // HUD, then modal
    std::shared_ptr<const WindowLayer> encounter_base; // visual-only prefix of the prior authored page

    const std::shared_ptr<const WindowLayer> &visible_hud() const {
        return layers[0] ? layers[0] : encounter_base;
    }
};
struct PendingEncounterBase {
    encounter::Lease source;
    std::shared_ptr<const WindowLayer> layer;
} g_pending_encounter_base;

// Pixels live in the two display-field regions, disjoint from draw/readback
// scratch. The render owner replaces this tuple after the previous submit and
// native surface attempt have completed.
struct RetainedPicture {
    bool available = false, widescreen = false;
    ::at1::camera::AspectRatio aspect = ::at1::camera::classic_aspect;
    bool pc_scene = false, texture_scene = false, source_viewport_matches = true;
    at1::dialogue_scene::Receipt side_balloon;
    desktop_input::GeometryReceipt pointer_geometry;
    std::uint64_t frame = 0;
    std::uint64_t revision = 0;
    std::uint64_t pointer_source = 0;
    std::uint64_t capture_frame = 0; // inline vblank has no queued pointer ACK token
    host_presentation::Clock::time_point capture_deadline{};
    host_presentation::Clock::time_point repeat_after{};
    PresentationClock::time_point motion_deadline{};
    host_presentation::SourceEdge::MotionTiming original_timing;
    std::uint64_t held_world_of{};
    At1HalTexture held_world_color{};
    ::at1::scene_motion::SourceTime motion_timeline;
    std::uint32_t blit[8] = {};
    WindowPicture window;
} g_picture;
constexpr std::size_t delayed_source_capacity=4;
bool g_scheduled_presentation = false;
bool g_scheduled_window_visible = false;
bool g_scheduled_surface_visible = false;
// Only an explicitly selected short source window records these transitions.
// Both surface executors append to the journal; shutdown owns all output.
class SourceLedger {
    using Clock=PresentationClock;
    struct Sample {
        const char *phase;
        std::uint64_t frame,related,detail;
        Clock::time_point due,begin,end;
    };
    std::array<Sample,256> samples_{};
    std::array<std::array<const char *,7>,12> gates_{};
    std::mutex mutex_;
    std::size_t used_{},omitted_{};

    static const host_presentation::SourceAckWindow &range() {
        static const auto selection=[] {
            const auto *env=std::getenv("AT1_HELD_SOURCE_LEDGER");
            const auto window=env ? host_presentation::SourceAckWindow::parse(env)
                                  : host_presentation::SourceAckWindow{};
            const auto length=window.last-window.first+1;
            return length>=3 && length<=12 ? window : host_presentation::SourceAckWindow{};
        }();
        return selection;
    }
public:
    bool enabled() const { return range().first; }
    bool includes(std::uint64_t frame) const { return range().includes(frame); }
    void record(const char *phase,std::uint64_t frame,std::uint64_t related=0,Clock::time_point due={},
                std::uint64_t detail=0,Clock::time_point begin={},bool gate=false) {
        const auto &selected=range();
        if (!selected.includes(frame)) return;
        std::lock_guard lock(mutex_);
        if (gate) {
            auto &gates=gates_[frame-selected.first];
            if (std::ranges::find(gates,phase)!=gates.end()) return;
            const auto empty=std::ranges::find(gates,nullptr);
            if (empty==gates.end()) return;
            *empty=phase;
        }
        const auto end=Clock::now();
        if (used_<samples_.size())
            samples_[used_++]={phase,frame,related,detail,due,begin==Clock::time_point{} ? end : begin,end};
        else ++omitted_;
    }
    void finish() {
        if (!range().first) return;
        std::lock_guard lock(mutex_);
        const auto ns=[](Clock::time_point t) {
            return static_cast<long long>(std::chrono::duration_cast<std::chrono::nanoseconds>(t.time_since_epoch()).count());
        };
        for (std::size_t i=0;i<used_;++i) {
            const auto &s=samples_[i];
            std::fprintf(stderr,"[source-ledger] frame=%llu phase=%s related=%llu detail=%llu due_ns=%lld begin_ns=%lld end_ns=%lld\n",
                static_cast<unsigned long long>(s.frame),s.phase,static_cast<unsigned long long>(s.related),
                static_cast<unsigned long long>(s.detail),ns(s.due),ns(s.begin),ns(s.end));
        }
        std::fprintf(stderr,"[source-ledger-end] records=%zu omitted=%zu\n",used_,omitted_);
        used_=omitted_=0;
        gates_={};
    }
} source_ledger;
// Atomic only for terminal device-loss retirement from the submit worker.
std::atomic<std::uint64_t> g_pending_present_source{0}, g_inflight_present_source{0};
std::array<std::atomic<std::uint64_t>,delayed_source_capacity> g_delayed_tokens{};
std::atomic<bool> g_present_inflight{false};
// Render owner only. The due source keeps its turn across a busy post handoff.
std::uint64_t g_canonical_worker_source = 0;
std::uint64_t g_inflight_retained_revision = 0;
std::uint64_t g_overlay_revision = 0, g_inflight_overlay_revision = 0;
std::atomic<std::uint64_t> g_presented_overlay_revision{0};
std::atomic<std::uint64_t> g_retained_revision{0}, g_retained_presented{0}, g_retained_unique{0}, g_unseen_retired{0};
// Read by the render owner only after observing an idle post worker.
std::uint64_t g_last_native_source{};
PresentationClock::time_point g_last_native_shown{};
std::atomic<std::uint64_t> g_motion_native_shown{};
// Render-owner only. A successfully displayed interior pose earns priority
// for its exact successor seal, including slots on the nominal grid.
std::uint64_t g_motion_shown_successor_revision{};

void retire_pending_picture(std::uint64_t replacing = 0) {
    if (const auto source = g_pending_present_source.exchange(0)) {
        ++g_unseen_retired;
        if (tail_trace::defer_slow_steps()) {
            const auto now=tail_trace::Clock::now();
            tail_trace::slow_journal().add("source-retire","retained",native_pointer_source_frame(source),replacing,0,now,now);
        }
        source_ledger.record(replacing ? "pending-superseded" : "pending-reset",
                             native_pointer_source_frame(source),replacing,g_picture.motion_deadline);
        native_pointer_presented(source, false);
    }
}
void start_present(std::uint64_t source, bool retained_source = false, std::uint64_t older_revision = 0) {
    g_inflight_retained_revision = older_revision ? older_revision : retained_source ? g_picture.revision : 0;
    g_inflight_overlay_revision = g_overlay_revision;
    g_inflight_present_source.store(source);
    g_present_inflight.store(true);
}
// Presentation owner only: never read the EE's latest frame or mutable draw.
// Zero is an untracked redraw, not a submitted choice snapshot.
using WindowReceipts=std::array<at1::window_ui::PresentTicket,2>;
void acknowledge_present(std::uint64_t frame,bool success,WindowReceipts receipts={},
                         bool source_viewport_matches=true,at1::dialogue_scene::Receipt side={},desktop_input::GeometryReceipt geometry={}) {
    if (!g_present_inflight.exchange(false)) return; // terminal loss and completion cannot both retire it
    const auto source=g_inflight_present_source.exchange(0);
    if (g_inflight_retained_revision) {
        const auto prior = g_retained_presented.exchange(success ? g_inflight_retained_revision : 0);
        if (success && prior != g_inflight_retained_revision) ++g_retained_unique;
    }
    if (success) {
        if (source) desktop_input::pointer_bridge().shown_scene(
            native_pointer_source_timeline(source),native_pointer_source_frame(source),false,geometry);
        g_presented_overlay_revision.store(g_inflight_overlay_revision,std::memory_order_release);
        if (frame && source && host_presentation::interpolation_hz()) {
            g_last_native_source = frame;
            g_last_native_shown = PresentationClock::now();
            ++g_motion_native_shown;
        }
    }
    host_presentation::completed(success,frame);
    at1::window_ui::commit_presented(receipts,success);
    const auto scanout=native_pointer_source_frame(source);
    if (!side.shown_at(scanout)) side={};
    if (source) {
        native_pointer_presented(source,success,source_viewport_matches,side,std::move(geometry));
        source_ledger.record(success ? "ack-shown" : "ack-failed",scanout,frame);
    }
    if (success && source_viewport_matches && side && tail_trace::includes(scanout)) {
        std::fprintf(stderr,"[dialogue-side-present] timeline=%llu source=%llu paint=%llu generation=%llu slot=%x serial=%llu dx=%d x_scale=%.8f\n",
            static_cast<unsigned long long>(native_pointer_source_timeline(source)),
            static_cast<unsigned long long>(scanout),static_cast<unsigned long long>(side.source),
            static_cast<unsigned long long>(side.generation),unsigned(side.slot),
            static_cast<unsigned long long>(side.serial),side.dx,double(side.x_scale));
    }
}
void fail_lost_presentation() {
    desktop_input::pointer_bridge().forget_scene();
    if (g_present_inflight.exchange(false)) {
        const auto source = g_inflight_present_source.exchange(0);
        host_presentation::completed(false);
        if (source) native_pointer_presented(source, false);
    }
    retire_pending_picture();
    for (auto &pending:g_delayed_tokens)
        if (const auto token=pending.exchange(0)) native_pointer_presented(token,false);
}

enum Pipeline { kSceneDraw, kNativeUi, kPipelines };
const char *const kEntryPoints[kPipelines] = {"scene_draw", "scene_canvas"};
constexpr bool native_command(Pipeline pipeline) { return pipeline==kSceneDraw || pipeline==kNativeUi; }

constexpr std::uint32_t kParamStride = 256;
constexpr std::uint32_t kPrimWords = 28;
// Shape kind occupies the low byte; the native surface sampling hint uses bit 8.
constexpr std::uint32_t kKindMask = 0xFFu, kUpscaledSource = 0x100u;
constexpr std::uint32_t kSetupWords = 40; // native material record; words 25..39 are reserved
static_assert(kPrimWords==hse::kShapeWords && kSetupWords==hse::kSetupWords && kParamStride/4==hse::kParamWords);
constexpr std::uint32_t kMipWords = 8;     // the mipmap words of a setup, in a table beside the setups (Batch::mips, make_mip)


Mode g_mode = Mode::off;
// Only the synchronous startup owner may unwind to the player launcher. A
// driver callback or background worker must keep its existing fatal policy.
thread_local bool g_initializing = false;
[[noreturn]] void initialization_failure(const char *message) {
    if (g_initializing) throw std::runtime_error(message);
    std::exit(EXIT_FAILURE);
}
std::uint64_t g_dispatches[kPipelines] = {}, g_submits = 0;
std::uint64_t g_mip_setups = 0, g_mip_shapes = 0, g_filter_setups = 0, g_filter_shapes = 0;  // the mipmaps line of stats(): setups and shapes that read levels above 0 / only pick the filter per pixel

// A spontaneous callback can run on a driver/library thread. Publish only a
// terminal flag and bounded diagnostics: no exception, WGPU call or teardown.
std::atomic<bool> g_device_lost{false};
void on_device_lost(At1HalDevice const *, At1HalDeviceLostReason reason, At1HalStringView message, void *) {
    if (reason == At1HalDeviceLostReason_CallbackCancelled || reason == At1HalDeviceLostReason_FailedCreation) return;
    g_device_lost.store(true, std::memory_order_release);
    const auto length = message.data ? (message.length == AT1_HAL_STRLEN ? std::strlen(message.data) : message.length) : 0;
    std::fprintf(stderr, "[gpu] device lost reason=%d: %.*s\n", int(reason), int(std::min<std::size_t>(length, 2048)), message.data ? message.data : "");
}
[[noreturn]] void exit_failed_presentation() {
    fail_lost_presentation(); // no retained source or queued native attempt survives
    // The submit worker may be the owner here. Normal exit runs its own
    // atexit drain(), which would wait forever for this same busy worker.
    std::fflush(stderr);
    std::_Exit(EXIT_FAILURE);
}
void require_live_device() {
    if (!g_device_lost.load(std::memory_order_acquire)) return;
    ::ps2::terminal_log::report("%s", "[gpu] terminal device loss: refusing further native GPU work (no renderer fallback)\n");
    exit_failed_presentation();
}

void require_presented(At1HalStatus status, const char *route, std::uint64_t frame) {
    require_live_device();
    if (status == At1HalStatus_Success) return;
    // A failed present cannot acknowledge this picture. The HAL adapter has
    // consumed its acquisition; keep this distinct from a retryable acquire.
    ::ps2::terminal_log::report("[gpu] terminal surface present failure: route=%s frame=%llu status=%u; refusing further native GPU work\n",
        route, static_cast<unsigned long long>(frame), static_cast<unsigned>(status));
    exit_failed_presentation();
}

At1HalContext g_instance = nullptr;
At1HalAdapter g_adapter = nullptr;
At1HalSurface g_surface = nullptr;
present_capture::Capture g_present_capture; // same owner/handoff as the active swap-chain image
SurfaceTarget g_surface_target{};
At1HalTextureFormat g_surface_format = At1HalTextureFormat_Undefined;
At1HalPresentMode g_present_mode = At1HalPresentMode_Fifo;
int g_boot_present_request = 0;
std::uint32_t g_frame_latency = 0;  // pictures the swap chain may keep in flight; 0 = the library's default (2)
std::uint32_t g_surface_width = 0, g_surface_height = 0;
At1HalRenderPipeline g_blit = nullptr;
At1HalBuffer g_blit_params = nullptr;
bool g_pc_scene = false;
At1HalBindGroupLayout g_blit_layout = nullptr;
struct RetainedSceneTexture {
    hw::SceneTexture texture;
    At1HalBindGroup group{};
} g_scene_texture;
struct DelayedSource {
    RetainedPicture picture;
    RetainedSceneTexture texture;
};
std::array<DelayedSource,delayed_source_capacity> g_delayed_sources;
std::size_t g_delayed_head{}, g_delayed_count{};
void retire_scene_texture() {
    if (g_scene_texture.group) at1HalBindGroupRelease(g_scene_texture.group);
    g_scene_texture = {};
}
void retire_delayed_source(const char *reason,std::uint64_t related=0) {
    if (!g_delayed_count) return;
    auto &front=g_delayed_sources[g_delayed_head];
    if (const auto source=g_delayed_tokens[g_delayed_head].exchange(0)) {
        ++g_unseen_retired;
        source_ledger.record(reason,native_pointer_source_frame(source),related,front.picture.motion_deadline,
                             front.picture.held_world_of);
        native_pointer_presented(source,false);
    }
    if (front.texture.group) at1HalBindGroupRelease(front.texture.group);
    front={};
    g_delayed_head=(g_delayed_head+1)%g_delayed_sources.size();
    --g_delayed_count;
}
void retain_delayed_source() {
    if (g_delayed_count==g_delayed_sources.size()) retire_delayed_source("retire-overflow",g_picture.frame);
    const auto slot=(g_delayed_head+g_delayed_count)%g_delayed_sources.size();
    auto &next=g_delayed_sources[slot];
    next={g_picture,g_scene_texture};
    at1HalBindGroupAddRef(next.texture.group);
    g_delayed_tokens[slot].store(g_pending_present_source.exchange(0));
    ++g_delayed_count;
    source_ledger.record("retain",next.picture.frame,next.picture.held_world_of,next.picture.motion_deadline,g_delayed_count);
}
void retire_delayed_sources(const char *reason) {
    while (g_delayed_count) retire_delayed_source(reason);
}
const RetainedPicture *find_retained_source(std::uint64_t frame) {
    if (frame && g_picture.frame==frame) return &g_picture;
    for (std::size_t i=0;i<g_delayed_count;++i) {
        const auto &picture=g_delayed_sources[(g_delayed_head+i)%g_delayed_sources.size()].picture;
        if (picture.frame==frame) return &picture;
    }
    return nullptr;
}
std::uint64_t pending_original_token() {
    const auto &pending=g_delayed_count ? g_delayed_tokens[g_delayed_head] : g_pending_present_source;
    return pending.load(std::memory_order_acquire);
}
std::uint64_t pending_original_frame() {
    return native_pointer_source_frame(pending_original_token());
}
bool clocked_original(const RetainedPicture &picture) {
    const auto &timing=picture.original_timing;
    return timing.epoch && g_scheduled_window_visible && host_presentation::source_edge.original_clocked() &&
        timing.epoch==host_presentation::source_edge.timing_epoch();
}
PresentationClock::time_point original_surface_deadline(const RetainedPicture &picture) {
    const auto &timing=picture.original_timing;
    return host_presentation::boundary.original_deadline(timing.deadline,timing.nominal_period,timing.epoch);
}
bool begin_source_surface(const RetainedPicture &picture,bool original) {
    if (!original) return host_presentation::begin();
    const auto &timing=picture.original_timing;
    return host_presentation::boundary.begin_original(timing.deadline,timing.nominal_period,timing.epoch);
}
// The overlay (overlay.hpp): the quick menu's panel, drawn over the game's picture in the present pass with alpha blending. Its pixels
// sit in a storage buffer like everything else here (no texture: the same code on every native backend).
struct Overlay {
    At1HalRenderPipeline pipeline = nullptr;
    At1HalTextureFormat format = At1HalTextureFormat_Undefined;
    At1HalBindGroupLayout layout = nullptr;
    At1HalBindGroup group = nullptr;
    At1HalBuffer pixels = nullptr, rect = nullptr;
    std::uint64_t capacity = 0;  // bytes of `pixels`
    std::uint32_t x = 0, y = 0, width = 0, height = 0;
    bool on = false;
} g_overlay;
struct WindowLayer {
    at1::window_ui::Packet packet;
    // Presentation tickets belong to a source frame; unchanged GPU data does not.
    struct Payload {
        At1HalBindGroup group=nullptr;
        At1HalBuffer surface=nullptr,draws=nullptr,atlas=nullptr;
        std::size_t draw_capacity{},atlas_capacity{};
        ~Payload() {
            if(group)at1HalBindGroupRelease(group);
            if(surface)at1HalBufferRelease(surface);
            if(draws)at1HalBufferRelease(draws);
            if(atlas)at1HalBufferRelease(atlas);
        }
    };
    std::shared_ptr<const Payload> gpu;
};
at1::window_ui::Pictures<WindowLayer> g_window_pictures;
At1HalRenderPipeline g_window_pipeline=nullptr;
At1HalTextureFormat g_window_format=At1HalTextureFormat_Undefined;
At1HalBindGroupLayout g_window_layout=nullptr;
WindowReceipts encode_window_ui(At1HalRenderPass pass,const WindowPicture &window,
                                at1::window_ui::FittedViewport fitted,bool canonical);
WindowReceipts g_encoded_window_receipts{}; // sync completion only; async copies into its job
std::uint32_t g_scale = 1;
int g_render_percent = 0; // nonzero only for output-driven primary startup with a drawable
std::uint32_t g_sharp_2d = 1;

bool g_timestamps = false;
bool g_discrete_adapter = false;
std::uint32_t g_vendor_id = 0;  // PCI vendor id of the chosen adapter (0x8086 Intel), 0 when unknown
At1HalQuerySet g_queries = nullptr;
At1HalBuffer g_query_read = nullptr;
bool g_query_pending = false, g_query_ready = false;
std::uint64_t g_measured_ns = 0, g_measured = 0, g_total_passes = 0;
At1HalDevice g_device = nullptr;
At1HalLimits g_video_limits = AT1_HAL_LIMITS_INIT;
At1HalQueue g_queue = nullptr;
At1HalBuffer g_params = nullptr, g_data = nullptr;
std::uint64_t g_params_size = 0, g_data_size = 0;
At1HalBindGroupLayout g_layout = nullptr;
At1HalBindGroup g_group = nullptr;
struct Command {
    Pipeline pipeline;
    std::uint32_t x, y;
    std::uint32_t param;
    bool mip = false;  // source mip metadata is consumed by the native material owner
    std::uint32_t primitives{};
};

// PS2_HITCH_LOG=<ms>: what the graphics chip was given between two pictures (commands and workgroups per kind, bytes of data), kept for the
// last few pictures, so a slow hand-over can say what the chip was busy with (the Intel driver has no timestamp queries here).
struct HitchWork {
    std::uint32_t commands[16] = {};
    std::uint64_t groups[16] = {};
    std::uint64_t arena_bytes = 0;
    std::uint32_t submits = 0;
};
HitchWork g_hitch_now, g_hitch_before[3];

// PS2_BATCH_LOG=1: once per frame, why the drawing batches ended (docs/speed.md, "The arena dip")
enum Why { kWhyKey, kWhySize, kWhyFlush, kWhys };
const char *const kWhyName[kWhys] = {"target", "size", "other"};
Why g_why = kWhyFlush;
std::uint32_t g_why_runs[kWhys] = {}, g_why_prims[kWhys] = {};
const bool g_batch_log = std::getenv("PS2_BATCH_LOG") != nullptr;
const unsigned long long g_batch_log_frame = std::getenv("PS2_BATCH_LOG") ? std::strtoull(std::getenv("PS2_BATCH_LOG"), nullptr, 10) : 0;  // >1: print every "drawn-under" end of that frame
// PS2_GPU_WGPU_TIME=<frames>: the drawing thread's time inside each kind of wgpu call (wall clock, so the waits show as waits), and the
// calls, per frame, printed every <frames> vblanks (default 300). Off: one predictable branch per call site.
namespace wt {
enum Kind { kEncoder, kBeginPass, kSetPipeline, kSetGroup, kDispatch, kEndPass, kRenderPass, kFinish, kSubmit, kWrite, kPoll, kAcquire, kPresent,
            kWait, kCopy, kDrain, kKinds };
const char *const kName[kKinds] = {"create encoder", "begin compute pass", "set pipeline", "set bind group", "dispatch", "end compute pass", "present pass encode",
                                   "finish", "submit", "write buffer", "poll", "acquire (wait)", "present", "read-back waits", "copy/map other",
                                   "waiting for the submit thread"};
std::uint64_t g_post_ns = 0, g_post_jobs = 0;  // the submit thread's totals at the block's start (post::State)
bool post_totals(std::uint64_t &ns, std::uint64_t &jobs);
const unsigned g_every = [] {
    const char *v = std::getenv("PS2_GPU_WGPU_TIME");
    return v ? std::max(1u, static_cast<unsigned>(std::strtoul(v, nullptr, 10) ? std::strtoul(v, nullptr, 10) : 300)) : 0u;
}();
const bool g_on = g_every != 0;
std::uint64_t g_ns[kKinds] = {}, g_cpu[kKinds] = {}, g_calls[kKinds] = {}, g_bytes = 0, g_frames = 0, g_submits = 0;
std::chrono::steady_clock::time_point g_since;
double g_cpu_since = 0;
// The thread's own processor clock for the calls that may wait (not per dispatch: the clock costs a little): on Windows the thread's
// cycle counter, which counts at the time-stamp counter's rate (calibrated against the wall clock below), elsewhere CLOCK_THREAD_CPUTIME_ID in ns.
#if defined(_WIN32) && defined(__x86_64__)
extern "C" __declspec(dllimport) int __stdcall QueryThreadCycleTime(void *thread, unsigned long long *cycles);
extern "C" __declspec(dllimport) void *__stdcall GetCurrentThread();
std::uint64_t cpu_ticks() {
    unsigned long long c = 0;
    QueryThreadCycleTime(GetCurrentThread(), &c);
    return c;
}
double ticks_per_ns() {  // the time-stamp counter against the wall clock, measured once over 50 ms
    static const double rate = [] {
        const auto t0 = std::chrono::steady_clock::now();
        const std::uint64_t c0 = __builtin_ia32_rdtsc();
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        const std::uint64_t c1 = __builtin_ia32_rdtsc();
        return static_cast<double>(c1 - c0) / static_cast<double>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
    }();
    return rate;
}
#elif defined(CLOCK_THREAD_CPUTIME_ID)
std::uint64_t cpu_ticks() {
    timespec t{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    return static_cast<std::uint64_t>(t.tv_sec) * 1000000000ull + static_cast<std::uint64_t>(t.tv_nsec);
}
double ticks_per_ns() { return 1.0; }
#else
std::uint64_t cpu_ticks() { return 0; }
double ticks_per_ns() { return 1.0; }
#endif
constexpr bool kClocked[kKinds] = {false, false, false, false, false, true, true, true, true, true, true, true, true, true, true, true};
struct Scope {
    Kind kind;
    std::chrono::steady_clock::time_point from;
    std::uint64_t cpu_from = 0;
    explicit Scope(Kind k) : kind(k) {
        if (!g_on) return;
        from = std::chrono::steady_clock::now();
        if (kClocked[k]) cpu_from = cpu_ticks();
    }
    ~Scope() {
        if (!g_on) return;
        if (kClocked[kind]) g_cpu[kind] += cpu_ticks() - cpu_from;
        g_ns[kind] += static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - from).count());
        ++g_calls[kind];
    }
};
void restart() {
    for (int k = 0; k < kKinds; ++k) g_ns[k] = g_cpu[k] = g_calls[k] = 0;
    g_bytes = g_submits = 0;
    g_since = std::chrono::steady_clock::now();
    g_cpu_since = ps2::hitch::thread_cpu_ms();
    post_totals(g_post_ns, g_post_jobs);
}
// One line per block: wall ms a vblank, the thread's processor ms a vblank (GetThreadTimes / CLOCK_THREAD_CPUTIME_ID), and per kind of call
// "wall/processor ms (calls)" a vblank; the processor part only for the calls that may wait. Own work = thread processor ms - the calls' processor ms.
void frame() {
    if (!g_on) return;
    ++g_frames;
    if (g_frames <= g_every) {  // the first block only starts the clock: start-up and warm-up are left out
        if (g_frames == g_every) ticks_per_ns(), restart();
        return;
    }
    if (g_frames % g_every) return;
    const double f = g_every, wall = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - g_since).count() / f;
    const double thread = (ps2::hitch::thread_cpu_ms() - g_cpu_since) / f, rate = ticks_per_ns();
    double sum = 0, sum_cpu = 0;
    for (int k = 0; k < kKinds; ++k) {
        sum += static_cast<double>(g_ns[k]) / 1e6 / f;
        sum_cpu += kClocked[k] ? static_cast<double>(g_cpu[k]) / rate / 1e6 / f : static_cast<double>(g_ns[k]) / 1e6 / f;
    }
    std::fprintf(stderr, "[wgpu-time] %u vblanks: %.2f ms a vblank, thread processor %.2f ms, in wgpu %.3f ms (processor %.3f), own work %.2f ms, %.1f submits, %.0f KiB written;",
                 g_every, wall, thread, sum, sum_cpu, thread - sum_cpu, static_cast<double>(g_submits) / f, static_cast<double>(g_bytes) / 1024.0 / f);
    for (int k = 0; k < kKinds; ++k) {
        if (!g_calls[k]) continue;
        if (kClocked[k]) std::fprintf(stderr, " %s %.3f/%.3f ms (%.1f),", kName[k], static_cast<double>(g_ns[k]) / 1e6 / f, static_cast<double>(g_cpu[k]) / rate / 1e6 / f, static_cast<double>(g_calls[k]) / f);
        else std::fprintf(stderr, " %s %.3f ms (%.1f),", kName[k], static_cast<double>(g_ns[k]) / 1e6 / f, static_cast<double>(g_calls[k]) / f);
    }
    std::uint64_t post_ns = 0, post_jobs = 0;
    if (post_totals(post_ns, post_jobs))
        std::fprintf(stderr, " on the submit thread %.3f ms (%.1f jobs: writes, finish, submit, poll, present)", static_cast<double>(post_ns - g_post_ns) / 1e6 / f,
                     static_cast<double>(post_jobs - g_post_jobs) / f);
    std::fprintf(stderr, "\n");
    restart();
}
inline void write(At1HalQueue queue, At1HalBuffer buffer, std::uint64_t offset, const void *data, std::size_t size) {
    Scope s(kWrite);
    if (g_on) g_bytes += size;
    at1HalQueueWriteBuffer(queue, buffer, offset, data, size);
}
}  // namespace wt

std::vector<Command> g_commands;
std::vector<std::array<std::uint32_t, kParamStride / 4>> g_param_records;
struct Arena {
    std::unique_ptr<std::uint32_t[]> words;
    std::size_t used = 0, capacity = 0;

    std::uint32_t *grow(std::size_t count) {
        if (used + count > capacity) {
            std::size_t next = std::max<std::size_t>(capacity * 2, 1u << 20);
            while (next < used + count) next *= 2;
            auto bigger = std::make_unique_for_overwrite<std::uint32_t[]>(next);
            if (used) std::memcpy(bigger.get(), words.get(), used * 4);
            words = std::move(bigger);
            capacity = next;
        }
        std::uint32_t *at = words.get() + used;
        used += count;
        return at;
    }
    std::size_t size() const { return used; }
    bool empty() const { return !used; }
    void clear() { used = 0; }
    std::uint32_t *data() { return words.get(); }
    std::uint32_t &operator[](std::size_t i) { return words[i]; }
} g_arena;

// Keep exact, already-admitted immutable payloads in a private GPU buffer. The
// ordinary CPU arena still owns complete bytes (capture/replay and scene
// validation need them) and descriptors, so the shader ABI does not change.
// Only its GPU upload goes sparse, replaced with ordered on-device copies.
struct ResidentTransfer {
    std::uint64_t arena{}, resident{}, bytes{};
    bool warming{};  // arena -> resident on the first submission
};
struct ResidentTextures {
    struct Entry {
        // The GPU buffer owns the resident bytes. Keeping a strong CPU image
        // here would prevent the bounded DDS cache from evicting it, and a
        // larger replacement could never reach this owner's rollover path.
        std::weak_ptr<const at1::hd::Image> image;
        std::weak_ptr<const void> owner;
        const std::uint32_t *data{};
        std::size_t words{};
        std::uint64_t generation{}, serial{}, offset{};
        std::size_t warm_transfer{};
    };
    At1HalBuffer buffer=nullptr;
    std::uint64_t capacity{}, used{};
    bool rollover{};
    std::unordered_map<std::string,Entry> entries;
    // Localization aliases share immutable CPU blocks while retaining their
    // own Image geometry and sampling policy. Index only retained payloads;
    // a key replacement can leave a stale hint, so validate its owner below.
    std::unordered_map<const std::uint32_t *,std::string> payload_keys;
    std::vector<ResidentTransfer> transfers;

    void clear_entries() {
        entries.clear();payload_keys.clear();used=0;rollover=false;
    }
    void finish_submit() {
        transfers.clear();
        // The last encoder (or posted job) already owns all copies. The
        // next submit drains that job before reusing offsets on the queue.
        if(rollover)clear_entries();
    }
    void admit_payload(std::uint32_t arena_word,const std::shared_ptr<const void> &owner,
                       std::span<const std::uint32_t> payload,const std::string &key,
                       std::uint64_t generation,std::uint64_t serial,
                       const std::shared_ptr<const at1::hd::Image> &image={}) try {
        if(!buffer || !owner || payload.empty())return;
        const auto bytes=std::uint64_t(payload.size())*4;
        if(bytes<4096 || bytes>capacity)return; // tiny copies cost more in queue bookkeeping
        const auto at=std::uint64_t(arena_word)*4;
        if(!transfers.empty() && at<transfers.back().arena+transfers.back().bytes) {
            // Sparse upload requires disjoint appended payloads. If a caller
            // violates that contract, an earlier copy could overwrite its CPU
            // bytes or warm the wrong contents. Keep the full ordinary upload.
            transfers.clear();clear_entries();return;
        }
        const auto found=entries.find(key);
        // Shared payloads consume no additional GPU range, but their weak key
        // receipts must stay bounded too (16 MiB / the 4 KiB minimum payload).
        if(found==entries.end() && entries.size()>=4096) {rollover=true;return;}
        const auto initialized=[&](const Entry &e) {
            if(e.serial<serial)return true;
            if(e.serial!=serial || e.warm_transfer>=transfers.size())return false;
            const auto &warm=transfers[e.warm_transfer];
            // This encoder warms the original range before copying aliases.
            // The original host upload must never be skipped, even when the
            // same Image is admitted twice or a submit receipt has gone stale.
            return warm.warming && warm.resident==e.offset && warm.bytes==bytes &&
                   at>=warm.arena+warm.bytes;
        };
        if(found!=entries.end()) {
            const auto &e=found->second;
            const auto old=e.image.lock();
            const auto old_owner=e.owner.lock();
            const bool exact=old_owner && e.generation==generation && e.words==payload.size() &&
                ((old_owner==owner && e.data==payload.data()) || (old && image &&
                (old->width==image->width && old->height==image->height && old->format==image->format &&
                 old->art_profile==image->art_profile && old->blocks==image->blocks)));
            if(exact) {
                if(initialized(e))transfers.push_back({at,e.offset,bytes,false});
                return;
            }
        }
        const auto alias=payload_keys.find(payload.data());
        if(alias!=payload_keys.end()) {
            const auto retained=entries.find(alias->second);
            if(retained!=entries.end()) {
                const auto &e=retained->second;
                const auto retained_owner=e.owner.lock();
                if(retained_owner && e.generation==generation && e.data==payload.data() && e.words==payload.size()) {
                    // Copy the lease before replacing a key: each alias still
                    // owns its descriptor, but consumes no additional GPU bytes.
                    const Entry shared{image,owner,payload.data(),payload.size(),generation,e.serial,e.offset,e.warm_transfer};
                    entries.insert_or_assign(key,shared);
                    if(initialized(shared))transfers.push_back({at,shared.offset,bytes,false});
                    return;
                }
            }
        }
        if(bytes>capacity-used) {rollover=true;return;}
        // Never publish a cache entry unless its cold copy is also scheduled.
        if(transfers.size()==transfers.capacity())
            transfers.reserve(std::max<std::size_t>(16,transfers.capacity()*2));
        entries.insert_or_assign(key,Entry{image,owner,payload.data(),payload.size(),generation,serial,used,transfers.size()});
        transfers.push_back({at,used,bytes,true});
        used+=bytes;
        // This optional index may allocate. Publish it only after the cold
        // transfer owns the bytes, so a failed insertion cannot expose an
        // uninitialized resident entry or change the ordinary upload fallback.
        payload_keys.insert_or_assign(payload.data(),key);
    } catch(const std::bad_alloc &) {
        // The arena still contains this exact payload. Optional residency
        // must not affect draw admission or its replacement precedence.
    }
    void admit(std::uint32_t arena_word,const std::shared_ptr<const at1::hd::Image> &image,
               std::uint64_t generation,std::uint64_t serial) try {
        if(image)admit_payload(arena_word,image,{image->blocks.data(),image->blocks.size()},
                              "image:"+image->key,generation,serial,image);
    } catch(const std::bad_alloc &) {}
    template<class T> void admit_immutable(std::uint32_t arena_word,const std::shared_ptr<const T> &owner,
                                          std::span<const std::uint32_t> payload,std::uint64_t serial) try {
        // An address is only a lookup hint. The weak owner, retained data
        // range and submit generation above must still match on every hit.
        if(owner)admit_payload(arena_word,owner,payload,
            "owned:"+std::to_string(reinterpret_cast<std::uintptr_t>(owner.get())),0,serial);
    } catch(const std::bad_alloc &) {}
} g_texture_resident;

template<class Write>
void upload_arena(Arena &arena,std::span<const ResidentTransfer> transfers,Write write) {
    const auto write_part = [&](std::uint64_t offset,std::uint64_t bytes) {
        write(offset,arena.data()+offset/4,bytes);
    };
    std::uint64_t begin=0;
    for(const auto &copy:transfers)if(!copy.warming) {
        // Material payloads are scheduled in arena append order and cannot
        // overlap. Leave only those exact ranges for resident->arena copies.
        if(copy.arena>begin)write_part(begin,copy.arena-begin);
        begin=copy.arena+copy.bytes;
    }
    const auto bytes=std::uint64_t(arena.size())*4;
    if(bytes>begin)write_part(begin,bytes-begin);
}
// stats() can read totals off the render thread; encoded copies are not
// GPU completion or visible-pixel counters.
std::atomic<std::uint64_t> g_resident_hits{0},g_resident_cold{0},g_resident_host_bytes_skipped{0};
std::uint64_t encode_resident_textures(At1HalEncoder enc) {
    std::uint64_t hits=0,cold=0,skipped=0;
    for(const auto &copy:g_texture_resident.transfers) {
        if(copy.warming) {
            at1HalEncoderCopyBufferToBuffer(enc,g_data,copy.arena,g_texture_resident.buffer,copy.resident,copy.bytes);
            ++cold;
        } else {
            at1HalEncoderCopyBufferToBuffer(enc,g_texture_resident.buffer,copy.resident,g_data,copy.arena,copy.bytes);
            ++hits;skipped+=copy.bytes;
        }
    }
    if(hits) {
        g_resident_hits.fetch_add(hits,std::memory_order_relaxed);
        g_resident_host_bytes_skipped.fetch_add(skipped,std::memory_order_relaxed);
    }
    if(cold)g_resident_cold.fetch_add(cold,std::memory_order_relaxed);
    return skipped;
}
std::uint32_t g_setup_serials = 0;  // numbers the rebuilds of g_setup_cache

struct Range {
    std::uint64_t lo = ~0ull, hi = 0;
    bool overlaps(std::uint64_t a, std::uint64_t b) const { return lo < b && a < hi; }
    void add(std::uint64_t a, std::uint64_t b) {
        lo = std::min(lo, a);
        hi = std::max(hi, b);
    }
};

namespace owned_image=hw::native_image;
owned_image::Registry g_native_images;
std::map<owned_image::Texture::Key,std::weak_ptr<const owned_image::Texture>> g_image_bindings;
using PaletteViewKey=std::array<std::uint64_t,7>;
std::map<PaletteViewKey,std::weak_ptr<const owned_image::Palette>> g_palette_views;
std::optional<PaletteViewKey> g_palette_selection;
unsigned g_image_publications{};
std::shared_ptr<const owned_image::Palette> g_image_palette;
std::optional<::at1::display_resources::Turn> g_native_display;
struct SurfaceReadback {
    hw::SceneColorRead image;
    std::vector<std::uint32_t> pixels;
};
std::array<SurfaceReadback,2> g_surface_readbacks;

void reset_native_images();
owned_image::TextureLease bind_native_image(const std::uint32_t *,const std::uint32_t *,scene_source::ImageSource={},
                                          const scene_source::PaletteSource & = {},
                                          std::span<const scene_source::ImageSource> = {});

std::uint32_t g_dense_scene_w = 0, g_dense_scene_h = 0, g_dense_logical_w = 0, g_dense_logical_h = 0;
bool g_scene_target_wide = false;
bool g_hardware_scene_wide = false;
::at1::camera::AspectRatio g_hardware_scene_aspect = ::at1::camera::classic_aspect;

void native_scene_extent(std::uint32_t w, std::uint32_t h, std::uint32_t sw, std::uint32_t sh, bool wide,
                         std::optional<native_video::SceneExtent> hardware = {}, bool hardware_wide = false,
                         std::optional<::at1::camera::AspectRatio> aspect = {}) {
    if (g_dense_scene_w != w || g_dense_scene_h != h || g_dense_logical_w != sw || g_dense_logical_h != sh ||
        g_scene_target_wide != wide) {
        g_dense_scene_w = w;
        g_dense_scene_h = h;
        g_dense_logical_w = sw;
        g_dense_logical_h = sh;
        g_scene_target_wide = wide;
    }
    const auto projected=hardware.value_or(native_video::SceneExtent{w,h});
    g_hardware_scene_wide=hardware?hardware_wide:wide;
    g_hardware_scene_aspect=aspect.value_or(g_hardware_scene_wide ? ::at1::camera::wide_aspect : ::at1::camera::classic_aspect);
    hw::scene_extent(projected.width,projected.height,sw,sh,g_hardware_scene_wide,::at1::camera::x_scale(g_hardware_scene_aspect));
}

using native_storage::Words;

// Projected shape records are CPU inputs. The native scene consumes each
// open batch before commit. The diagnostics can inspect committed records
// in order until submit; the GPU consumes only native vertices and materials.
struct Shapes {
    Words words;
    std::size_t begin = 0;  // the first word of the open batch

    void append(const std::uint32_t *from, std::size_t count) {
        if (words.used + count > words.capacity) {
            std::size_t next = std::max<std::size_t>(words.capacity * 2, 1u << 20);
            while (next < words.used + count) next *= 2;
            auto bigger = std::make_unique_for_overwrite<std::uint32_t[]>(next);
            if (words.used) std::memcpy(bigger.get(), words.words.get(), words.used * 4);
            words.words = std::move(bigger);
            words.capacity = next;
        }
        std::memcpy(words.words.get() + words.used, from, count * 4);
        words.used += count;
    }
    // the open batch
    std::size_t size() const { return words.used - begin; }
    bool empty() const { return words.used == begin; }
    std::uint32_t *data() { return words.data() + begin; }
    const std::uint32_t *data() const { return words.data() + begin; }
    std::uint32_t &operator[](std::size_t i) { return words[begin + i]; }
    const std::uint32_t &operator[](std::size_t i) const { return words[begin + i]; }
    void clear() { words.used = begin; }  // drops the open batch's records (a batch the card took, a test)
    void commit() { begin = words.used; }
    // The submitted records are no longer needed; retain any open batch.
    void restart() {
        const std::size_t open = size();
        if (open && begin) std::memmove(words.data(), words.data() + begin, open * 4);
        words.used = open;
        begin = 0;
    }
} g_shapes;
std::vector<std::uint32_t> g_shape_params;  // diagnostic shape offsets in the logical combined arena
static const char *g_shader_backend = "unselected";

// The submit thread can stage source data, finish the encoder, submit, and
// present while the render owner begins the next frame. The handoff carries
// the GPU arena, parameter records, and the surface texture to present.
// Exactness: the queue sees the same operations in the same order. Only one hand-over is in flight, and every other queue or surface
// operation (a buffer write, a read-back, the next acquire, a resize) waits for it first (drain()), so nothing can slip in between.
// PS2_GPU_SUBMIT_THREAD=1 turns it on (see platform defaults in mode()).
// Diagnostics that time the owning thread still use synchronous submission.
namespace post {
struct Job {
    At1HalEncoder enc = nullptr;
    At1HalTexture texture = nullptr;  // present this surface texture after the submit (with its view)
    At1HalTextureView view = nullptr;
    std::uint64_t present_frame = 0;  // travels with this encoder/texture, never a later global frame
    std::uint64_t hse_submission = 0; // only qualified raster commands, never a present acknowledgement
    std::uint64_t motion_seal = 0;   // exact SceneSeal in this encoder, not a worker or display receipt
    std::uint64_t trace_frame = 0, trace_commands = 0;
    std::uint64_t frontier_frame = 0, frontier_serial = 0;
    const char *trace_route = "source-post";
    WindowReceipts window_receipts{};
    bool source_viewport_matches = true; // exact retained source geometry for this encoder
    at1::dialogue_scene::Receipt side_balloon;
    desktop_input::GeometryReceipt pointer_geometry;
    void (*render_wake)(){}; // captured before handing off this job

    At1HalBuffer data = nullptr, params = nullptr;
    bool measure = false, writes = false;  // writes: the job writes the arena and parameter records first
    bool blit = false;                     // and before them present()'s picture parameters
    std::uint32_t blit_words[8] = {};
    Arena arena;
    std::vector<ResidentTransfer> resident_transfers;
    std::vector<std::array<std::uint32_t, kParamStride / 4>> records;
};
struct State {
    // Single render producer and submit worker. Bit 0 owns the handoff;
    // bit 1 requests a render wake after that same mandatory job releases it.
    static constexpr std::uint32_t working=1, notify_render=2;
    std::atomic<std::uint32_t> busy{0};
    Job job;
    std::atomic<std::uint64_t> ns{0}, jobs{0};  // the thread's time in jobs, for PS2_GPU_WGPU_TIME
};
State *g_state = nullptr;  // made at the first hand-over and never freed (a detached thread may still wait on it at exit)
void (*render_wake)(){}; // render owner only; copied into each native job
void drain();
At1HalTexture g_present_texture = nullptr;  // present() sets it around submit(view): the texture the job presents and releases
bool g_presented_async = false;           // the last submit() handed its picture over: the job presents it
std::uint32_t g_blit[8] = {};             // present()'s picture parameters for the present pass, written by the next submit
bool g_blit_pending = false;
std::uint32_t g_blit_written[8] = {};
bool g_blit_valid = false;
// 0 inline, 1 queue writes and submission on the worker, 2 only finish/submit/present.
// Let substantial DX12 workloads overlap driver work with the next scene's
// recording on desktop CPUs. Small CPUs and other Windows backends keep
// the inline default; the explicit diagnostic override still wins.
int mode() {
    static const int m = [] {
        const char *v = std::getenv("PS2_GPU_SUBMIT_THREAD");
        if (std::getenv("PS2_PRESENT_LOG")) return 0;
#ifdef __linux__
        const int def = 1;
#elif defined(_WIN32)
        const int def = std::strcmp(g_shader_backend,"dx12")==0 && std::thread::hardware_concurrency()>=8 ? 2 : 0;
#else
        const int def = 0;
#endif
        const int r = v ? std::atoi(v) : def;
        if (r != 0 && !v) std::fprintf(stderr, "[gpu] submit thread mode=%d by default (PS2_GPU_SUBMIT_THREAD=0 turns it off)\n", r);
        return r;
    }();
    return m;
}
bool enabled() { return mode() != 0; }
}  // namespace post

struct BatchFringe {
    hw::SceneFringe scene;
    q38_source::Receipt source{}; // source alone does not authorize a draw
    std::array<std::uint32_t,kPrimWords> shape;
    std::array<std::uint32_t,kSetupWords> setup;
    bool present = false, refused = false;
};
struct FringeProof {
    std::uint64_t epoch, invocation, serial;
    std::size_t commands, prefix;
    hw::FringePosition position;
};
struct SpriteImageMaterial {
    scene_source::ImageSource image;
    scene_source::PaletteSource palette;
    owned_image::TextureLease texture;
    std::uint64_t surface{};
    bool operator==(const SpriteImageMaterial &) const = default;
};
struct Batch {
    Shapes &prims = g_shapes;
    struct SceneOnlySprite {
        std::uint32_t before;
        std::array<std::uint32_t,kPrimWords> shape;
    };
    std::vector<SceneOnlySprite> scene_only;
    std::vector<std::uint32_t> setups;
    std::vector<SpriteImageMaterial> images; // immutable source selection at the draw, one per setup
    std::vector<at1::hd::Request> hd; // raw source registers, not clamped setup fields
    std::array<hw::ScenePortrait, hw::kScenePortraitLimit> portraits;
    unsigned portrait_count = 0;
    bool portrait_overflow = false;
    std::array<hw::ScenePortrait, at1::presented_geometry::parts_capacity> pointer_parts;
    unsigned pointer_count=0;
    bool pointer_overflow=false;
    std::array<hw::ScenePartySprite,160> party;
    unsigned party_count = 0;
    struct ActorTip {
        std::uint64_t source{}, serial{};
        std::uint32_t slot{}, ordinal{};
    } actor_tip;
    bool party_overflow = false;
    BatchFringe fringe;
    std::optional<FringeProof> fringe_proof;
    std::vector<unsigned> battle_caption; // same setup index, exact sprite UV selector
    std::vector<std::uint32_t> mips;  // kMipWords per setup, the same index as `setups` (make_mip)
    bool any_mip = false;             // a setup of the batch has mipmap words that are not zero: the table goes to the chip
    std::uint32_t setup_serial = 0;  // the cache serial of the setup that is the last one of `setups`; 0: none (see draw)
    std::uint64_t key = ~0ull;
    std::uint64_t color_resource{},depth_resource{};
    int minx = 1 << 30, miny = 1 << 30, maxx = -1, maxy = -1;
    std::uint32_t fbp = 0, fbw = 0, fpsm = 0, zbp = 0, zpsm = 0;
    bool zte = false, zwrite = false;
} g_batch;

struct SetupCache {
    std::uint32_t generation = ~0u, serial = 0;
    std::uint64_t color_resource{},depth_resource{};
    std::uint64_t attr = ~0ull;
    std::uint32_t setup[kSetupWords] = {};
    std::uint32_t mip[kMipWords] = {};
    std::uint32_t mip_top = 0;  // the highest mip level a pixel of this setup can read (make_mip); 0: only the base texture
    std::uint32_t flags = 0;
    std::uint64_t key = 0;
} g_setup_cache;

At1HalStringView view(const char *s) { return At1HalStringView{s, AT1_HAL_STRLEN}; }

std::uint32_t z_max(std::uint32_t psm) {
    switch (psm) {
    case PSMZ24: return 0xFFFFFFu;
    case PSMZ16: case PSMZ16S: return 0xFFFFu;
    default: return 0xFFFFFFFFu;
    }
}

std::uint32_t f2u(float f) {
    std::uint32_t v;
    std::memcpy(&v, &f, 4);
    return v;
}

std::uint32_t push_params(const std::initializer_list<std::uint32_t> values) {
    std::array<std::uint32_t, kParamStride / 4> record{};
    std::size_t i = 0;
    for (std::uint32_t v : values) record[i++] = v;
    g_param_records.push_back(record);
    return static_cast<std::uint32_t>(g_param_records.size() - 1);
}

void dispatch_linear(Pipeline p, std::uint32_t items, std::uint32_t param) {
    const std::uint32_t groups = (items + 63) / 64;
    if (!groups) return;
    g_commands.push_back({p, std::min(groups, 1024u), (groups + 1023) / 1024, param});
}

constexpr std::uint32_t kCacheWords = 4u << 20;
constexpr std::size_t kCacheMinBytes = 256;

struct CacheEntry {
    std::uint64_t key;
    std::uint32_t offset, words;
    std::size_t bytes;
    std::uint64_t used;
    std::array<std::uint32_t,10> destination{};
    std::uint64_t written_after{};
    std::uint64_t hd_lifetime{}, battle_lifetime{};
    std::weak_ptr<const at1::native_ui::HighGlyph> ink_owner{};
};

At1HalBuffer g_cache = nullptr;
std::vector<std::uint32_t> g_cache_copy;
std::deque<CacheEntry> g_cache_ring;
std::unordered_multimap<std::uint64_t, CacheEntry *> g_cache_index;
std::unordered_map<std::uint64_t, std::uint32_t> g_cache_seen;
std::uint32_t g_cache_head = 0;
std::uint64_t g_serial = 1;
// Only a complete, byte-checked New Game scratch upload can start a scan.
// Submit serial revokes the anchors even on profile/replay submission paths.
struct Rgb24ScratchPlan {
    std::uint64_t serial{};
    std::array<unsigned,28> uploads{};
    unsigned count{};
} g_rgb24_scratch_plan;
CacheEntry *g_cache_entry = nullptr;
// Inserts advance through the ring contiguously. Entries used by this submit
// cannot be evicted, so at most one wrap (two dirty spans) fits before submit.
// Retain bytes in the existing CPU mirror, not a second per-image staging arena.
Range g_cache_dirty[2];

// The caller has drained the previous submit job. Its reads precede these writes;
// this submit's reads follow them, including the profile/capture/readback routes.
void cache_flush_writes() {
    for (Range &r : g_cache_dirty) {
        if (r.lo < r.hi) {
            wt::write(g_queue, g_cache, r.lo, g_cache_copy.data() + r.lo / 4, r.hi - r.lo);
        }
        r = Range{};
    }
}

std::uint64_t content_key(const std::uint8_t *p, std::size_t n) {
    std::uint64_t h = static_cast<std::uint64_t>(n) * 0x9E3779B97F4A7C15ull;
    const auto mix = [&h](std::uint64_t v) {
        h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
        h *= 0xBF58476D1CE4E5B9ull;
    };
    const std::size_t step = std::max<std::size_t>(8, (n / 64) & ~static_cast<std::size_t>(7));
    std::uint64_t v;
    for (std::size_t i = 0; i + 8 <= n; i += step) {
        std::memcpy(&v, p + i, 8);
        mix(v);
    }
    v = 0;
    std::memcpy(&v, p + n - std::min<std::size_t>(n, 8), std::min<std::size_t>(n, 8));
    mix(v);
    return h;
}

bool cache_find(std::uint64_t key, const std::uint8_t *bytes, std::size_t n, std::uint32_t &offset) {
    const auto [first, last] = g_cache_index.equal_range(key);
    for (auto it = first; it != last; ++it) {
        CacheEntry &e = *it->second;
        if (e.bytes != n || std::memcmp(g_cache_copy.data() + e.offset, bytes, n) != 0) continue;
        e.used = g_serial;
        offset = e.offset;
        g_cache_entry = &e;
        return true;
    }
    return false;
}

bool cache_insert(std::uint64_t key, const std::uint8_t *bytes, std::size_t n, std::uint32_t &offset) {
    const auto words = static_cast<std::uint32_t>((n + 3) / 4 + 1);
    if (words > kCacheWords / 4) return false;
    const auto evict_front = [] {
        CacheEntry &front = g_cache_ring.front();
        if (front.used == g_serial) return false;
        const auto [first, last] = g_cache_index.equal_range(front.key);
        for (auto it = first; it != last; ++it)
            if (it->second == &front) {
                g_cache_index.erase(it);
                break;
            }
        g_cache_ring.pop_front();
        return true;
    };
    if (g_cache_head + words > kCacheWords) {
        while (!g_cache_ring.empty() && g_cache_ring.front().offset >= g_cache_head)
            if (!evict_front()) return false;
        g_cache_head = 0;
    }
    // Retire only an actual intersection. Before the first wrap the oldest
    // entries lie BEHIND the head: evicting them here falsely hit the current-
    // submit pin and made queue_upload submit after almost every small image.
    while (!g_cache_ring.empty() && g_cache_ring.front().offset < g_cache_head + words &&
           g_cache_ring.front().offset + g_cache_ring.front().words > g_cache_head)
        if (!evict_front()) return false;
    offset = g_cache_head;
    std::uint32_t *to = g_cache_copy.data() + offset;
    to[words - 1] = 0;
    to[words - 2] = 0;
    std::memcpy(to, bytes, n);
    const std::uint64_t lo = static_cast<std::uint64_t>(offset) * 4, hi = static_cast<std::uint64_t>(offset + words) * 4;
    Range &dirty = g_cache_dirty[0].lo == ~0ull || g_cache_dirty[0].hi == lo ? g_cache_dirty[0] : g_cache_dirty[1];
    dirty.add(lo, hi);
    g_cache_ring.push_back({key, offset, words, n, g_serial});
    g_cache_entry = &g_cache_ring.back();
    g_cache_index.emplace(key, &g_cache_ring.back());
    g_cache_head += words;
    return true;
}

std::uint32_t arena_append(const void *bytes, std::size_t size) {
    const std::uint32_t offset = static_cast<std::uint32_t>(g_arena.size());
    const std::size_t words = (size + 3) / 4 + 1;
    std::uint32_t *to = g_arena.grow(words);
    to[words - 2] = 0;
    to[words - 1] = 0;
    std::memcpy(to, bytes, size);
    return offset;
}

float u2f(std::uint32_t u) {
    float f;
    std::memcpy(&f, &u, 4);
    return f;
}

#include "at1_hd_gpu.inc"

bool scene_requires_mip_selection(std::span<const std::uint32_t> setups,
                                  std::span<const std::uint32_t> mips) {
    const auto count = setups.size() / kSetupWords;
    if (setups.size() % kSetupWords || mips.size() != count * kMipWords) return true;
    for (std::size_t i = 0; i < count; ++i) {
        const auto flags = setups[i * kSetupWords];
        const auto mip = mips[i * kMipWords];
        if (!(flags & 2u) || !mip) continue;
        const auto mag = (mip >> 4) & 1u;
        if (mag != ((flags >> 14) & 1u)) return true;
        const auto k = (mip >> 16) & 0xfffu; // signed 7.4
        if ((mip & 1u) && (k == 0 || (k & 0x800u))) continue;
        const auto max_level = (mip >> 1) & 7u;
        const auto min = (mip >> 5) & 7u;
        if ((max_level != 0 && min >= 2) || mag != (min == 1 || min >= 4)) return true;
    }
    return false;
}

void reset_batch() {
    if(hse::raster_count && !g_shapes.empty())hse::raster_discard_open(g_serial,g_shapes.begin);
    Batch &b = g_batch;
    b.prims.clear();
    b.portrait_count = 0;
    b.pointer_count=0;b.pointer_overflow=false;
    b.party_count = 0;
    b.actor_tip={};
    b.party_overflow = false;
    b.scene_only.clear();
    b.portrait_overflow = false;
    b.fringe.present = b.fringe.refused = false;
    b.fringe_proof.reset();
    b.setups.clear();
    b.images.clear();
    b.hd.clear();
    b.battle_caption.clear();
    b.mips.clear();
    b.any_mip = false;
    b.setup_serial = 0;
    b.key = ~0ull;
    b.minx = b.miny = 1 << 30;
    b.maxx = b.maxy = -1;
}

// Capture the canonical neighbour at its actual append, never by searching
// for a matching later sprite.
static void append_batch_shape(Batch &b, const std::uint32_t (&shape)[kPrimWords],
                               const hw::FringeCandidate *candidate = nullptr,
                               const q38_source::Receipt *source = nullptr) {
    const auto neighbour = static_cast<std::uint32_t>(b.prims.size()/kPrimWords);
    b.prims.append(shape,kPrimWords);
    if (source && !q38_source::current(*source)) return;
    if (!candidate && !source) return;
    auto &mark = b.fringe;
    if (mark.present || shape[0] >= b.setups.size()/kSetupWords ||
        !hw::fringe_neighbour_sprite(shape[1],b.setups[shape[0]*kSetupWords+14])) {
        mark.refused = true;
        return;
    }
    mark.scene = {neighbour,candidate?*candidate:hw::FringeCandidate{}};
    mark.source = source?*source:q38_source::Receipt{};
    std::copy_n(shape,kPrimWords,mark.shape.begin());
    std::copy_n(b.setups.data()+shape[0]*kSetupWords,kSetupWords,mark.setup.begin());
    mark.present = true;
}

static const BatchFringe *planned_batch_marker(const Batch &b, std::uint32_t original_prims,
                                              std::size_t original_setup_words, std::uint32_t prims,
                                              std::uint32_t hd_offset) {
    const auto &mark = b.fringe;
    // The stock result of plan_hd has no shape edits. A replacement table
    // supplies no identity mapping: refuse even equal-size transformations.
    if (!mark.present || mark.refused || hd_offset != ~0u || prims != original_prims ||
        b.prims.size() != std::size_t(prims)*kPrimWords || b.setups.size() != original_setup_words ||
        mark.scene.neighbour >= prims) return nullptr;
    const auto *r = b.prims.data()+mark.scene.neighbour*kPrimWords;
    // Compare the final records, including setup drift since append.
    if (!std::equal(mark.shape.begin(),mark.shape.end(),r) || r[0] >= b.setups.size()/kSetupWords ||
        !std::equal(mark.setup.begin(),mark.setup.end(),b.setups.data()+r[0]*kSetupWords)) return nullptr;
    if (mark.source.invocation && !q38_source::current(mark.source)) return nullptr;
    return &mark;
}

static const hw::SceneFringe *planned_batch_fringe(const Batch &b, std::uint32_t original_prims,
                                                  std::size_t original_setup_words, std::uint32_t prims,
                                                  std::uint32_t hd_offset) {
    const auto *mark=planned_batch_marker(b,original_prims,original_setup_words,prims,hd_offset);
    return mark && (!mark->source.invocation || mark->scene.candidate.current.ready) ? &mark->scene : nullptr;
}

// The immutable texture lease preserves pixels across subsequent native draws.
static const std::uint32_t *fringe_prefix_setup(const Batch &b) {
    if (b.prims.empty()) return nullptr;
    const auto si = b.prims.data()[0];
    return si < b.setups.size()/kSetupWords ? b.setups.data()+si*kSetupWords : nullptr;
}

static bool fringe_proof_current(const FringeProof &proof, const Batch &b, std::size_t prefix) {
    const auto &position = proof.position;
    return proof.serial == g_serial && position.lifetime &&
        (!position.awaiting_clear || prefix == proof.prefix) &&
        position == hw::scene_fringe_position(position.material,fringe_prefix_setup(b));
}

static void revalidate_batch_fringe(Batch &b, std::uint32_t original_prims, std::size_t original_setup_words,
                                    std::uint32_t prims, std::uint32_t hd_offset) {
    if (!b.fringe.present || !b.fringe.source.invocation) return;
    const auto *mark = planned_batch_marker(b,original_prims,original_setup_words,prims,hd_offset);
    const auto &proof = b.fringe_proof;
    if (!mark || !proof || proof->epoch != mark->source.epoch || proof->invocation != mark->source.invocation ||
        !fringe_proof_current(*proof,b,mark->scene.neighbour)) b.fringe.refused = true;
}

// Source setup records belong to native material draws and palette tracking.
// CT16 and the rolling 640x32 CT24 backdrop have no palette sampling.
// Any other setup referring to the same slot vetoes it, even if its draw is
// later culled. In particular an indexed reader keeps its slot even if its
// palette address aliases a framebuffer being faded.
// The CLUT ring cannot wrap back to a live destination within this submit.
enum class WaveProbe { none, audit, reference, off };
static bool scene_audit_includes(std::uint64_t frame);
static WaveProbe wave_probe() {
    static const auto probe = [] {
        const auto mode = os::env("AT1_WAVE_QA");
        return mode == "reference" ? WaveProbe::reference : mode == "off" ? WaveProbe::off :
               !os::env("PS2_GPU_SCENE_AUDIT").empty() || mode == "audit" ? WaveProbe::audit : WaveProbe::none;
    }();
    return probe;
}

static constexpr unsigned kWaveBatchLimit = 4096;
static std::uint64_t g_wave_native_only_joined = 0;

static bool same_strip_material(const std::uint32_t *s, const std::uint32_t *t) {
    // Direct CT16 does not sample the CLUT. All other effective state must match.
    return std::equal(s,s+22,t) && std::equal(s+23,s+kSetupWords,t+23);
}

// A row and a column are the same fixed-UV material, transposed. The
// half-open geometry still belongs to the original kicks in both routes.
static int wave_strip_axis(const std::uint32_t *r) {
    if ((r[1]&kKindMask)!=1) return -1;
    for (int axis=0; axis<2; ++axis) {
        const auto along=axis^1;
        const float width=u2f(r[6+axis]);
        if (width>=1.0f/16 && width<=1.0f && u2f(r[6+along])>=16.0f &&
            u2f(r[15+axis])>=8 && u2f(r[18+axis])-u2f(r[15+axis])==16 && u2f(r[15+along])==8)
            return axis;
    }
    return -1;
}
static bool wave_strip_shape(const std::uint32_t *r) {
    return wave_strip_axis(r)>=0;
}
static bool wave_strip_fits(const std::uint32_t *r, int axis, unsigned width, unsigned height) {
    if (axis<0) return false;
    const std::array edge{width*16u+8u,height*16u+8u};
    return u2f(r[18+axis])<=float(edge[axis]) && u2f(r[18+(axis^1)])==float(edge[axis^1]);
}

// The strip producer emits one source texel per kick, in fixed UVs.
// Recognize the actual renderer contract, not a frame, color, ELF PC or
// recycled address. Whole-box consumers do not qualify.
static bool wave_batch(const Batch &b, unsigned count, unsigned hd) {
    if (!g_pc_scene || hse::raster_count ||
        at1_scene_provenance::enabled.load(std::memory_order_relaxed) ||
        hd != ~0u || b.any_mip || b.zwrite || b.portrait_count || b.fringe.present ||
        !count || count > kWaveBatchLimit) return false;
    constexpr auto conditions = 2u|8u|16u|32u|512u|2048u|8192u|16384u;
    constexpr auto optional = 32768u; // TEXA AEM only
    for (unsigned i=0;i<count;++i) {
        const auto *r = b.prims.data()+i*kPrimWords;
        const auto *s = b.setups.data()+r[0]*kSetupWords;
        const int axis=wave_strip_axis(r);
        const unsigned tw=s[15]&255u, th=s[15]>>8u;
        if (tw>9u || th>9u) return false;
        const auto width=1u<<tw, height=1u<<th;
        if ((r[1] != (1u|kUpscaledSource) && r[1] != (1u|hw::kSceneRenderedTexture)) ||
            (s[0]&~optional) != conditions ||
            s[3] != PSMCT24 || s[4] || s[6] != PSMZ16S || s[7] != ((0x48u<<12)|0x200u) ||
            s[14] != PSMCT16 || s[24] != ~0u || (s[12]&31u) || !s[13] || s[13]*64u < width ||
            width>512 || height>512 || s[2]*64u>640u ||
            r[24]>s[23] || (r[13]>>24)*std::max(s[20]&255u,(s[20]>>8)&255u)>128u*128u ||
            axis<0 || ((r[2]>>(16*axis))&65535u)!=((r[3]>>(16*axis))&65535u) ||
            (r[3]>>16)>=448u ||
            (r[3]&65535u)>=s[2]*64u ||
            !wave_strip_fits(r,axis,width,height)) return false;
        if (s[12]!=b.setups[12] || s[13]!=b.setups[13] || s[15]!=b.setups[15]) return false;
    }
    return true;
}

static hw::SceneBatch scene_input(const Batch &b,const std::uint32_t *shapes,std::uint32_t count) {
    hw::scene_position(static_cast<std::uint32_t>(g_commands.size()));
    return {shapes,count,b.setups.data(),static_cast<std::uint32_t>(b.setups.size()/kSetupWords),
        b.fbp,b.fbw,b.fpsm,b.zbp,b.zpsm,b.zte,b.zwrite,
        b.minx,b.miny,b.maxx,b.maxy,frame_count()};
}

static void record_scene_input(const Batch &b,hw::SceneBatch batch,std::uint32_t material) {
    batch.input_source=ps2::gs::input_source_frame();
    batch.color_resource=b.color_resource;batch.depth_resource=b.depth_resource;
    batch.audit_wide=batch.wide_only && scene_audit_includes(batch.frame);
    batch.mipmaps={b.mips.data(),b.mips.size()};
    static std::vector<owned_image::TextureLease> images;
    images.clear();
    images.resize(batch.setup_count);
    for(unsigned i=0;i<batch.setup_count && i<b.images.size();++i) images[i]=b.images[i].texture;
    batch.native_images=images;
    static std::vector<std::uint64_t> surfaces;
    surfaces.assign(batch.setup_count,0);
    for(unsigned i=0;i<batch.setup_count && i<b.images.size();++i)
        surfaces[i]=b.images[i].surface;
    batch.surface_sources=surfaces;
    const bool mip_selection=b.any_mip && scene_requires_mip_selection(b.setups,b.mips);
    hw::scene_batch(batch,mip_selection,material,{g_arena.data(),g_arena.size()});
}

void flush_batch() {
    Batch &b = g_batch;
    if (b.prims.empty()) {
        b.key = ~0ull;
        return;
    }
    std::uint32_t prims = static_cast<std::uint32_t>(b.prims.size() / kPrimWords);
    const auto original_prims=prims;
    const auto original_setup_words=b.setups.size();
    const std::uint32_t hd_offset = [&]{
        const GifWork::Scope sample(GifWork::hd);
        return plan_hd(prims);
    }();
    const std::uint32_t prim_offset = static_cast<std::uint32_t>(b.prims.begin);  // the records stay where draw() wrote them (g_shapes, kept by commit() below); place_shapes adds the arena's size at submit
    const std::uint32_t setup_offset = arena_append(b.setups.data(), b.setups.size() * 4);
    // The mipmap table only when a setup of the batch has one (the draw program then reads it for every setup; prm 9 is ~0 otherwise)
    const std::uint32_t mip_offset = b.any_mip && b.mips.size() / kMipWords == b.setups.size() / kSetupWords ? arena_append(b.mips.data(), b.mips.size() * 4) : 0xFFFFFFFFu;
    const std::uint32_t snapshot_lo=0,snapshot_hi=0;
    revalidate_batch_fringe(b,original_prims,original_setup_words,prims,hd_offset);
    if (g_pc_scene) {
        const GifWork::Scope sample(GifWork::scene);
        const auto *scene_prims=b.prims.data();
        auto scene_count=prims;
        if (!b.scene_only.empty()) {
            // Preserve producer order when joining shapes that lie outside
            // the source scissor but inside the native camera aperture.
            static std::vector<std::uint32_t> merged;
            merged.clear(); merged.reserve((prims+b.scene_only.size())*kPrimWords);
            std::uint32_t first=0;
            for (const auto &item:b.scene_only) {
                const auto *start=b.prims.data();
                merged.insert(merged.end(),start+first*kPrimWords,start+item.before*kPrimWords);
                merged.insert(merged.end(),item.shape.begin(),item.shape.end());
                first=item.before;
            }
            merged.insert(merged.end(),b.prims.data()+first*kPrimWords,b.prims.data()+prims*kPrimWords);
            scene_prims=merged.data();
            scene_count+=static_cast<std::uint32_t>(b.scene_only.size());
        }
        auto lb=scene_input(b,scene_prims,scene_count);
        lb.frozen_snapshot=snapshot_hi>snapshot_lo;
        const bool same_ordinals=b.scene_only.empty() && prims==original_prims && b.setups.size()==original_setup_words;
        lb.portraits={b.portraits.data(),b.portrait_count};
        lb.portrait_ordinals_valid=!b.portrait_overflow && same_ordinals;
        lb.pointer_parts={b.pointer_parts.data(),b.pointer_count};
        lb.pointer_ordinals_valid=!b.pointer_overflow && same_ordinals;
        lb.fringe=same_ordinals ? planned_batch_fringe(b,original_prims,original_setup_words,prims,hd_offset) : nullptr;
        lb.party={b.party.data(),b.party_count};
        lb.party_ordinals_valid=!b.party_overflow && same_ordinals;
        if (same_ordinals && b.actor_tip.serial) {
            lb.actor_tip_ordinal=b.actor_tip.ordinal;
            lb.actor_tip_source=b.actor_tip.source;
            lb.actor_tip_serial=b.actor_tip.serial;
            lb.actor_tip_slot=b.actor_tip.slot;
        }
        record_scene_input(b,lb,hd_offset);
    }
    const std::uint32_t param = push_params({0u,prim_offset,setup_offset,prims,0u,
        snapshot_lo,snapshot_hi,1u,0u,mip_offset,hd_offset});
    if (g_batch_log) {
        if (g_batch_log_frame > 1 && frame_count() == g_batch_log_frame) std::fprintf(stderr, "[break] %s %u\n", kWhyName[g_why], prims);
        ++g_why_runs[g_why];
        g_why_prims[g_why] += prims;
        g_why = kWhyFlush;
    }
    g_commands.push_back({kSceneDraw, std::min(prims, 1024u), (prims + 1023) / 1024, param, mip_offset != 0xFFFFFFFFu});
    g_commands.back().primitives = prims;
    at1_scene_provenance::gpu_batch(g_serial,prim_offset,prims,static_cast<unsigned>(g_commands.size()-1),param);
    if(hse::raster_count)hse::raster_batch(g_serial,prim_offset,prims,static_cast<unsigned>(g_commands.size()-1),param,
        static_cast<unsigned>(b.setups.size()/kSetupWords),prims!=original_prims);
    g_shape_params.push_back(param);
    b.prims.commit();
    reset_batch();
}

// The ranges are made again only when the batch's box grew; the check is inlined, as draw() asks for every textured shape.
void emit_all() {
    flush_batch();
}

void submit(At1HalTextureView present_view = nullptr, std::uint64_t present_frame = 0);

void flush_all() {
    emit_all();
}

void on_error(At1HalDevice const *, At1HalErrorType type, At1HalStringView message, void *) {
    const auto bytes = message.data ? (message.length == AT1_HAL_STRLEN ? std::strlen(message.data) : message.length) : 0;
    ::ps2::terminal_log::report("[gpu] fatal error %d: %.*s\n", static_cast<int>(type), static_cast<int>(std::min<std::size_t>(bytes, 2048)), message.data ? message.data : "");
    // The native callback can run during a queue call while the game/submit
    // threads still own their data. Neither re-enter the renderer nor run
    // process-wide atexit/destructors on those live owners.
    std::fflush(stderr);
    std::_Exit(EXIT_FAILURE);
}

void pump() {
    if (g_device) at1HalDevicePoll(g_device, true, nullptr);
}

void wait_until(const bool &flag) {
    while (!flag) pump();
}

void query_mapped(At1HalMapAsyncStatus status, At1HalStringView, void *) {
    if (status == At1HalMapAsyncStatus_Success) g_query_ready = true;
    else g_query_pending = false;
}

// Independent of PS2_HITCH_LOG/PS2_PRESENT_LOG: observe the shipping sync or
// worker route without opting into their synchronous diagnostic submission mode.
struct LiveStep {
    using Clock = std::chrono::steady_clock;
    enum Phase { drain, fence, finish, queue, acquire, present, count };
    static constexpr const char *names[]{"drain", "oldest-fence", "finish", "queue", "acquire", "present"};
    static unsigned threshold_ms() {
        static const unsigned value = [] {
            const char *s = std::getenv("AT1_GPU_LIVE_TRACE_MS");
            if (!s || !*s) return 0u;
            char *end = nullptr;
            const auto ms = std::strtoul(s, &end, 10);
            return end == s || *end || ms > 60000 ? 0u : static_cast<unsigned>(ms);
        }();
        return value;
    }
    Phase phase;
    const char *route;
    std::uint64_t frame, commands;
    unsigned queued;
    Clock::time_point start = threshold_ms() ? Clock::now() : Clock::time_point{};
    tail_trace::Scope tail{names[phase],frame,commands,queued};
    ~LiveStep() {
        if (!threshold_ms()) return;
        const auto end=Clock::now();
        const double ms = std::chrono::duration<double, std::milli>(end - start).count();
        if (ms < threshold_ms()) return;
        if (tail_trace::defer_slow_steps()) {
            tail_trace::slow_journal().add(names[phase],route,frame,commands,queued,start,end);
            return;
        }

        static std::array<std::atomic<unsigned>, count> slow{}, stall{};
        const auto n = slow[phase].fetch_add(1, std::memory_order_relaxed) + 1;
        // A severe stall after many ordinary paced presents must not be
        // hidden by the sampling rate. Cap these extra records per phase.
        if (n > 20 && n % 100 &&
            (ms < 50.0 || stall[phase].fetch_add(1, std::memory_order_relaxed) >= 32)) return;
        std::fprintf(stderr, "[gpu-live] phase=%s route=%s context_frame=%llu commands=%llu indexed_before=%u ms=%.3f slow=%u\n",
                     names[phase], route, static_cast<unsigned long long>(frame),
                     static_cast<unsigned long long>(commands), queued, ms, n);
    }
};

// A drained CPU handoff is not a completed GPU submission. The render owner
// admits live work after post::drain(), then either submits itself or hands
// that slot to the single post worker. The next owner drains before reuse.
struct LiveSubmissions {
    static constexpr unsigned default_limit = 2, max_limit = 4, capture_limit = 1;
    // Private same-binary QA selection, fixed before first admission. Invalid
    // values never silently opt into a different latency/memory budget.
    static unsigned limit() {
        static const unsigned depth = [] {
            const char *value = std::getenv("AT1_GPU_SUBMISSION_DEPTH_QA");
            if (!value || !*value) return default_limit;
            if (value[0] >= '2' && value[0] <= '4' && value[1] == '\0') {
                const auto selected = static_cast<unsigned>(value[0] - '0');
                std::fprintf(stderr, "[gpu] qualification: live submission depth=%u\n", selected);
                return selected;
            }
            std::fprintf(stderr, "[gpu] invalid AT1_GPU_SUBMISSION_DEPTH_QA; using depth=%u (expected 2, 3 or 4)\n",
                         default_limit);
            return default_limit;
        }();
        return depth;
    }
    std::array<At1HalSubmissionIndex, max_limit> fences{};
    At1HalSubmissionIndex last{}, completed{}, seal_index{};
    std::uint64_t epoch{}, seal_frame{};
    host_presentation::Clock::time_point seal_produced{};
    unsigned size = 0, next = 0;
    std::atomic<std::uint64_t> waits{0}, partial_retirements{0};

    void bind_queue() {
        ++epoch;
        size=next=0;
        last=completed=seal_index=seal_frame=0;
        seal_produced={};
    }

    void retire_through(At1HalSubmissionIndex index) {
        // A successful completion for this queue also completes its prefix.
        if (index<=completed || index>last) return;
        completed=index;
        while (size && fences[(next+max_limit-size)%max_limit]<=completed) --size;
    }

    void collect() {
        // HAL already owns the fence and observes it during the existing
        // polls. Reuse that completed prefix without another callback ring,
        // callback allocation or GPU query for every renderer submission.
        const auto done=std::min(last,at1HalDeviceGetCompletedSubmissionIndex(g_device));
        if (done>completed && done<last) partial_retirements.fetch_add(1,std::memory_order_relaxed);
        retire_through(done);
    }

    void admit(const char *route = "gpu", std::uint64_t frame = 0) {
        require_live_device();
        // A source-bound capture can allocate a full drawable readback.
        // Keep less overlapping work from attach until its exact capture(s)
        // retire. This is independent of the driver's swapchain image hint.
        const unsigned budget = g_present_capture.armed() ? capture_limit : limit();
        if (size>=budget) {
            collect();
            // Refresh the actual completed prefix without waiting before
            // deciding that the oldest indexed fence must block.
            if (size>=budget) poll();
        }
        while (size >= budget) {
            const LiveStep step{LiveStep::fence, route, frame, 0, size};
            const auto oldest = fences[(next + max_limit - size) % max_limit];
            at1HalDevicePoll(g_device, true, &oldest);
            require_live_device();
            collect();
            waits.fetch_add(1, std::memory_order_relaxed);
        }
    }
    // Render owner only after a nonblocking CPU handoff check. Reserve one
    // credit for canonical work; neither motion nor a repeat waits on a fence.
    bool try_spare(bool refresh_completion = false) {
        if (g_present_capture.armed()) return false;
        const auto optional_limit = limit()-1;
        // Motion also consumes exact source/draw/last-reader fences even
        // when queue occupancy is below the limit; idle repeats don't.
        if (refresh_completion || size >= optional_limit) collect();
        if ((refresh_completion && size) || size >= optional_limit) poll();
        return size < optional_limit;
    }

    At1HalSubmissionIndex submit(At1HalCommandBuffer cmd, const char *route = "gpu", std::uint64_t frame = 0,
                              std::uint64_t commands = 0, std::uint64_t motion_seal = 0) {
        if (!cmd) {
            ::ps2::terminal_log::report("[gpu] direct HAL recording failed: route=%s frame=%llu\n", route,
                static_cast<unsigned long long>(frame));
            exit_failed_presentation();
        }
        return submit(std::span(&cmd,1),route,frame,commands,motion_seal);
    }
    At1HalSubmissionIndex submit(std::span<const At1HalCommandBuffer> batch, const char *route, std::uint64_t frame,
                              std::uint64_t commands = 0, std::uint64_t motion_seal = 0) {
        // HAL owns the submission fence. An error may have executed part of
        // the batch, so it cannot be retried or acknowledged as a picture.
        const LiveStep step{LiveStep::queue, route, frame, commands, size};
        const auto fence = at1HalSubmit(g_queue,batch.size(),batch.data());
        require_live_device(); // a returned submit may have reported terminal loss via its callback
        if (!fence) {
            ::ps2::terminal_log::report("[gpu] direct HAL submission failed: route=%s frame=%llu\n", route,
                static_cast<unsigned long long>(frame));
            exit_failed_presentation();
        }
        last=fence;
        if (motion_seal) { seal_frame=motion_seal; seal_index=fence; seal_produced=host_presentation::Clock::now(); }
        fences[next] = fence;
        next = (next + 1) % max_limit;
        ++size;
        collect();
        return fence;
    }
    void poll() {
        at1HalDevicePoll(g_device, false, nullptr);
        require_live_device();
        collect();
    }
} g_live_submissions;

template<bool RenderOwner = false>
void poll_finished_present() {
    // SurfacePresent is ordered after QueueSubmit, not after CPU delivery
    // of queue-completion callbacks. Service those callbacks after release
    // and before this CPU owner hands the queue/bookkeeping over.
    if constexpr (RenderOwner) {
        const GifWork::Scope detail(GifWork::poll);
        wt::Scope scope(wt::kPoll);
        g_live_submissions.poll();
    } else {
        g_live_submissions.poll();
    }
}

// Register only after the exact command buffer reaches the real queue, on
// whichever owner submitted it. The existing device polls deliver the status;
// no new wait, pool allocation, present, or replay dependency.
void hse_submitted(std::uint64_t serial) {
    using Stage=hse::RasterStage;
    if(!serial || !hse::raster_submit_status(serial,Stage::prepared,Stage::submitted))return;
    static std::array<std::atomic<std::uint64_t>,16> callbacks{};
    for(auto &token:callbacks){
        std::uint64_t idle=0;
        if(!token.compare_exchange_strong(idle,serial))continue;
        At1HalQueueWorkDoneCallbackInfo cb=AT1_HAL_QUEUE_WORK_DONE_CALLBACK_INFO_INIT;
        cb.userdata1=&token;
        cb.callback=[](At1HalQueueWorkDoneStatus status,At1HalStringView,void *data) {
            const auto owner=static_cast<std::atomic<std::uint64_t> *>(data)->exchange(0);
            hse::raster_submit_status(owner,Stage::submitted,
                status==At1HalQueueWorkDoneStatus_Success?Stage::completed:Stage::failed);
        };
        at1HalQueueOnSubmittedWorkDone(g_queue,cb);
        return;
    }
    hse::raster_submit_status(serial,Stage::submitted,Stage::unobserved);
}

namespace post {

// Both submit owners serialize through drain(). Reuse only the exact uniform
// already queued for this buffer; compute-only submissions never consume it.
void write_picture_uniform(const std::uint32_t (&words)[8], bool worker) {
    if (g_blit_valid && std::memcmp(g_blit_written, words, sizeof words) == 0) return;
    if (worker) at1HalQueueWriteBuffer(g_queue, g_blit_params, 0, words, sizeof words);
    else wt::write(g_queue, g_blit_params, 0, words, sizeof words);
    std::memcpy(g_blit_written, words, sizeof words);
    g_blit_valid = true;
}

// Ordered uploads, encoder finish and submit, optional timestamp map, and
// present/release. Deliver opportunistic GPU receipts before CPU handoff;
// for a surface job they are not a dependency of the actual present.
void run(Job &j) {


    require_live_device();
    const auto from = std::chrono::steady_clock::now();

    if (j.blit) write_picture_uniform(j.blit_words, true);
    j.blit = false;
    if (j.writes) {
        upload_arena(j.arena,j.resident_transfers,[&](auto offset,auto *bytes,auto size){
            at1HalQueueWriteBuffer(g_queue,j.data,offset,bytes,size);
        });
        at1HalQueueWriteBuffer(g_queue, j.params, 0, j.records.data(), j.records.size() * kParamStride);
    }


    const auto frontier_begin = j.frontier_frame ? tail_trace::Clock::now() : tail_trace::Clock::time_point{};
    At1HalCommandBuffer cmd;
    {
        const LiveStep step{LiveStep::finish, j.trace_route, j.trace_frame, j.trace_commands, g_live_submissions.size};
        cmd=at1HalEncoderFinish(j.enc,nullptr);
    }
    require_live_device();
    const auto frontier_queue = j.frontier_frame ? tail_trace::Clock::now() : tail_trace::Clock::time_point{};
    g_live_submissions.submit(cmd, j.trace_route, j.trace_frame, j.trace_commands, j.motion_seal);
    const auto frontier_end = j.frontier_frame ? tail_trace::Clock::now() : tail_trace::Clock::time_point{};
    j.motion_seal=0;
    hse_submitted(j.hse_submission);
    j.hse_submission=0;

    at1HalCommandBufferRelease(cmd);
    if (j.enc) at1HalEncoderRelease(j.enc);

    if (j.measure) {
        At1HalBufferMapCallbackInfo cb = AT1_HAL_BUFFER_MAP_CALLBACK_INFO_INIT;
        cb.callback = query_mapped;
        at1HalBufferMapAsync(g_query_read, At1HalMapMode_Read, 0, 16, cb);
    }
    if (!j.view) {

        g_live_submissions.poll();
    }
    if (j.view) {
        source_ledger.record("surface-post",j.present_frame,j.trace_frame);
        require_live_device();
        At1HalStatus status;
        {
            const LiveStep step{LiveStep::present, j.trace_route, j.trace_frame, 0, g_live_submissions.size};
            status = at1HalSurfacePresent(g_surface);
        }
        require_presented(status, j.trace_route, j.present_frame);
        acknowledge_present(j.present_frame,true,j.window_receipts,j.source_viewport_matches,j.side_balloon,j.pointer_geometry);
        if (g_present_capture.pending()) g_present_capture.complete(g_device, true);
        at1HalTextureViewRelease(j.view);
        at1HalTextureRelease(j.texture);

        poll_finished_present();
    } else if (j.present_frame) {
        // A tracked presentation that lost its view must retire negatively;
        // ordinary compute-only jobs are not failed presentation attempts.
        acknowledge_present(j.present_frame, false,j.window_receipts);
    }
    j.present_frame = 0;
    j.window_receipts={};
    j.enc = nullptr;
    j.view = nullptr;
    j.texture = nullptr;
    j.arena.clear();
    j.resident_transfers.clear();
    j.records.clear();
    if (j.frontier_frame) {
        const auto ns=[](auto d) { return static_cast<long long>(std::chrono::duration_cast<std::chrono::nanoseconds>(d).count()); };
        std::fprintf(stderr,"[at1-gpu-frontier-post] frame=%llu serial=%llu begin=%lld end=%lld finish_ns=%lld queue_ns=%lld\n",
            static_cast<unsigned long long>(j.frontier_frame),static_cast<unsigned long long>(j.frontier_serial),
            ns(frontier_begin.time_since_epoch()),ns(frontier_end.time_since_epoch()),
            ns(frontier_queue-frontier_begin),ns(frontier_end-frontier_queue));
        j.frontier_frame=j.frontier_serial=0;
    }
    g_state->ns += static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - from).count());
    ++g_state->jobs;
}

#ifdef _WIN32
extern "C" __declspec(dllimport) void *__stdcall GetModuleHandleW(const wchar_t *name);
extern "C" __declspec(dllimport) void *__stdcall GetCurrentThread();
extern "C" __declspec(dllimport) void *__stdcall GetProcAddress(void *module, const char *name);
#endif
#ifdef _WIN32
// Same synchronization import already used by the GS/VU queue.
extern "C" __declspec(dllimport) int __stdcall WaitOnAddress(volatile void *, void *, std::size_t, unsigned long);
extern "C" __declspec(dllimport) void __stdcall WakeByAddressSingle(void *);
#endif
void wait_for_owner(std::uint32_t old) {
    auto &busy=g_state->busy;
    auto observed=busy.load(std::memory_order_acquire);
    while ((observed&State::working)==old) {
#ifdef _WIN32
        static_assert(sizeof(busy)==sizeof(observed) && std::atomic<std::uint32_t>::is_always_lock_free);
        WaitOnAddress(&busy,&observed,sizeof(observed),0xfffffffful);
#else
        busy.wait(observed,std::memory_order_acquire);
#endif
        observed=busy.load(std::memory_order_acquire);
    }
}
void wake_owner() {
#ifdef _WIN32
    WakeByAddressSingle(&g_state->busy);
#else
    g_state->busy.notify_one();
#endif
}

void loop() {
#ifdef _WIN32  // the name shows in profilers and speedcheck (SetThreadDescription, Windows 10 1607 on, looked up so older systems still start)
    using SetDescription = long(__stdcall *)(void *, const wchar_t *);
    if (void *kernel = GetModuleHandleW(L"kernel32.dll"))
        if (const auto set = reinterpret_cast<SetDescription>(GetProcAddress(kernel, "SetThreadDescription"))) set(GetCurrentThread(), L"ps2 submit");
#elif defined(__linux__)
    pthread_setname_np(pthread_self(), "ps2 submit");
#endif
    for (;;) {
        wait_for_owner(0);
        run(g_state->job);
        const auto notify=g_state->job.render_wake;
        const auto old=g_state->busy.exchange(0,std::memory_order_acq_rel);
        wake_owner();
        if ((old&State::notify_render) && notify) notify();
    }
}

bool try_idle() {
    return !g_state || !g_state->busy.load(std::memory_order_acquire);
}

void request_idle_wake() {
    if (!g_state || !render_wake) return;
    auto &busy=g_state->busy;
    auto observed=busy.load(std::memory_order_acquire);
    while (observed==State::working) {
        if (busy.compare_exchange_weak(observed,State::working|State::notify_render,
                                       std::memory_order_acq_rel,std::memory_order_acquire)) return;
    }
    // If the owner released before we armed it, retry on the render owner.
    if (!observed) render_wake();
}

void wait_idle_slice() {
    // The successor marker is already at the head. Avoid spinning the
    // window owner while keeping event processing and resets responsive.
#ifdef _WIN32
    auto &busy = g_state->busy;
    auto observed = busy.load(std::memory_order_acquire);
    if (observed) WaitOnAddress(&busy, &observed, sizeof observed, 1);
#else
    std::this_thread::yield();
#endif
}

void drain() {
    // The render owner is the only caller that can hand off another job.
    // Acquire of the idle state covers the finished queue work, texture
    // releases and present receipts. It does not imply GPU completion.
    if (try_idle()) return;
    wt::Scope s(wt::kDrain);
    const tail_trace::Scope tail("worker-drain", tail_trace::source_frame, g_state->job.trace_frame, g_state->job.trace_commands);
    // Trace metadata is immutable until completion; do not read mutable
    // submission counters or handles from the waiting thread.
    const LiveStep step{LiveStep::drain, g_state->job.trace_route, g_state->job.trace_frame, g_state->job.trace_commands, 0};
    wait_for_owner(1);
}

// Sole render owner only, after drain() or a successful try_idle(). Nothing
// else can hand off a job between that ownership proof and go().
Job &slot() {
    if (!g_state) {
        g_state = new State;
        std::thread(loop).detach();
        std::atexit([] { drain(); });  // the last picture is submitted before the library is torn down
    }
    return g_state->job;
}

void go() {
    g_state->job.render_wake=render_wake;
    g_state->busy.store(State::working,std::memory_order_release);
    wake_owner();
}
}  // namespace post

bool wt::post_totals(std::uint64_t &ns, std::uint64_t &jobs) {
    if (!post::g_state) return false;
    ns = post::g_state->ns;
    jobs = post::g_state->jobs;
    return true;
}

At1HalBuffer make_buffer(std::uint64_t size, At1HalBufferUsage usage) {
    if (size > g_video_limits.maxBufferSize || ((usage & At1HalBufferUsage_Storage) && size > g_video_limits.maxStorageBufferBindingSize)) {
        std::fprintf(stderr, "[video] buffer %llu bytes exceeds device bounds (storage %llu, buffer %llu); reduce output resolution or workload\n",
                     static_cast<unsigned long long>(size), static_cast<unsigned long long>(g_video_limits.maxStorageBufferBindingSize),
                     static_cast<unsigned long long>(g_video_limits.maxBufferSize));
        initialization_failure("GPU buffer exceeds device limits; reduce the output resolution");
    }
    At1HalBufferDescriptor d = AT1_HAL_BUFFER_DESCRIPTOR_INIT;
    d.size = size;
    d.usage = usage;
    At1HalBuffer buffer = at1HalDeviceCreateBuffer(g_device, &d);
    if (!buffer) {
        std::fprintf(stderr, "[video] GPU buffer allocation failed (%llu bytes); reduce output resolution\n", static_cast<unsigned long long>(size));
        initialization_failure("GPU buffer allocation failed; reduce the output resolution");
    }
    return buffer;
}

At1HalBindGroup make_group(At1HalBuffer params, At1HalBuffer data) {
    At1HalBindGroupEntry entries[3]{AT1_HAL_BIND_GROUP_ENTRY_INIT,AT1_HAL_BIND_GROUP_ENTRY_INIT,AT1_HAL_BIND_GROUP_ENTRY_INIT};
    entries[0].binding=2;entries[0].buffer=params;entries[0].size=kParamStride;
    entries[1].binding=3;entries[1].buffer=data;entries[1].size=AT1_HAL_WHOLE_SIZE;
    At1HalBindGroupDescriptor descriptor=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;
    entries[2].binding=6;entries[2].buffer=g_cache;entries[2].size=AT1_HAL_WHOLE_SIZE;
    descriptor.layout=g_layout;descriptor.entryCount=3;descriptor.entries=entries;
    return at1HalDeviceCreateBindGroup(g_device,&descriptor);
}

void rebuild_group() {
    if (g_group) at1HalBindGroupRelease(g_group);
    g_group = make_group(g_params, g_data);
}

// The CPU provenance readers use a logical address space of arena words
// followed by shape records. Keep their exact offsets after the arena stops growing.
void place_shapes() {
    const std::uint32_t base = static_cast<std::uint32_t>(g_arena.size());
    for (const std::uint32_t p : g_shape_params) g_param_records[p][1] += base;
    g_shape_params.clear();
}

// Stage shader-readable source and material data. Native shape inputs are CPU-only.
void upload_data() {
    upload_arena(g_arena,g_texture_resident.transfers,[](auto offset,auto *bytes,auto size){
        wt::write(g_queue,g_data,offset,bytes,size);
    });
}

void ensure_capacity() {
    bool changed = false;
    const std::uint64_t data_bytes = std::max<std::uint64_t>(g_arena.size() * 4, 16);
    if (data_bytes > g_data_size) {
        if (g_data) at1HalBufferRelease(g_data);
        g_data_size = std::max<std::uint64_t>(g_data_size * 2, (data_bytes + (4u << 20) - 1) & ~((4ull << 20) - 1));
        g_data = make_buffer(g_data_size, At1HalBufferUsage_Storage | At1HalBufferUsage_CopyDst |
            (g_texture_resident.buffer ? At1HalBufferUsage_CopySrc : At1HalBufferUsage(0)));
        changed = true;
    }
    const std::uint64_t param_bytes = std::max<std::uint64_t>(g_param_records.size(), 1) * kParamStride;
    if (param_bytes > g_params_size) {
        if (g_params) at1HalBufferRelease(g_params);
        g_params_size = std::max<std::uint64_t>(g_params_size * 2, std::max<std::uint64_t>(param_bytes, 64 * 1024));
        g_params = make_buffer(g_params_size, At1HalBufferUsage_Uniform | At1HalBufferUsage_CopyDst);
        changed = true;
    }
    if (changed || !g_group) rebuild_group();
}

At1HalBindGroup make_blit_group(At1HalTextureView texture) {
    if (!texture) return nullptr;
    At1HalBindGroupEntry entries[]{AT1_HAL_BIND_GROUP_ENTRY_INIT,AT1_HAL_BIND_GROUP_ENTRY_INIT};
    entries[0].binding=1;entries[0].buffer=g_blit_params;entries[0].size=32;
    entries[1].binding=2;entries[1].textureView=texture;
    auto descriptor=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;
    descriptor.layout=g_blit_layout;descriptor.entryCount=2;descriptor.entries=entries;
    return at1HalDeviceCreateBindGroup(g_device,&descriptor);
}

using MotionFence = ::at1::wgpu_scene::MotionFence;
bool motion_window_aperture(const RetainedPicture &,const RetainedPicture &,at1::ui_coordinates::DisplayMetrics);
bool motion_window_pair(const RetainedPicture &,const RetainedPicture &,at1::ui_coordinates::DisplayMetrics);
namespace motion {
// The recipe stays with the render owner. Only the command buffer that
// recorded its exact SceneSeal is allowed to return an indexed receipt.
std::optional<hw::SceneMotionFrame> recipe;
std::uint64_t request{}, layout{};
std::unique_ptr<SceneMotionOutput> output;
void (*render_wake)(){}; // render owner, snapshotted into the one finish job
const host_presentation::SourceAckSelection &trace_selection() {
    static const auto selection=[] {
        const auto *value=std::getenv("AT1_MOTION_PRESENT_TRACE");
        return value ? host_presentation::SourceAckSelection::parse(value) : host_presentation::SourceAckSelection{};
    }();
    return selection;
}

enum class PreparationResult {
    cost_limit, no_runway, finish_busy, backoff, unavailable, producer_pressure, native_pressure, held_source_pressure,
    held_slot_reserved, selected,
    queue_owner, queue_canonical, queue_pair, queue_cap, queue_credit, queue_source,
    queue_taken, queue_submitted, queue_refused,
    record_expired, record_refused, record_ready, finish_expired, finish_ready, finish_cancelled,
    ready_expired, ready_cancelled
};
class PreparationJournal {
    using Clock=PresentationClock;
    struct Sample {
        PreparationResult result;
        std::uint64_t before,after;
        unsigned ordinal;
        Clock::time_point now;
        Clock::duration runway,cost,finish_wall;
        std::uint64_t observed,required,finish_cpu_ticks;
    };
    template<std::size_t N>
    struct Lane {
        std::array<Sample,N> samples{};
        std::size_t size{},dropped{};
        void add(const Sample &sample) {
            if (size==samples.size()) { ++dropped; return; }
            samples[size++]=sample;
        }
    };
    std::mutex mutex_;
    Lane<32> outside_;
    Lane<160> selected_;
    std::array<std::pair<std::uint64_t,unsigned>,static_cast<unsigned>(PreparationResult::queue_refused)+1> last_reason_{};
public:
    void add(PreparationResult result,std::uint64_t before,std::uint64_t after,unsigned ordinal,
             Clock::time_point now,Clock::duration runway,Clock::duration cost,
             std::uint64_t observed=0,std::uint64_t required=0,Clock::duration finish_wall={},
             std::uint64_t finish_cpu_ticks=0) {
        const auto &selection=trace_selection();
        const bool selected=selection.includes(after);
        const auto kind=static_cast<unsigned>(result);
        if (!selection.count || (!selected && kind<=static_cast<unsigned>(PreparationResult::selected))) return;
        std::lock_guard lock(mutex_);
        if (kind<last_reason_.size()) {
            // Several adjacent slots may each reserve the same H turn.
            const auto key=std::pair{after,result==PreparationResult::held_slot_reserved ? 0u : ordinal};
            if (last_reason_[kind]==key) return;
            last_reason_[kind]=key;
        }
        const Sample sample{result,before,after,ordinal,now,runway,cost,finish_wall,observed,required,finish_cpu_ticks};
        if (selected) selected_.add(sample);
        else outside_.add(sample);
    }
    void finish() {
        std::lock_guard lock(mutex_);
        if (!trace_selection().count) return;
        constexpr const char *names[]{"cost-limit","no-runway","finish-busy","backoff","unavailable",
            "producer-pressure","native-pressure","held-source-pressure","held-slot-reserved","selected",
            "queue-owner","queue-canonical","queue-pair","queue-cap","queue-credit","queue-source",
            "queue-taken","queue-submitted","queue-refused",
            "record-expired","record-refused","record-ready","finish-expired","finish-ready","finish-cancelled",
            "ready-expired","ready-cancelled"};
        const auto dump=[&](const auto &lane) {
            for (std::size_t i=0;i<lane.size;++i) {
                const auto &s=lane.samples[i];
                const auto ns=std::chrono::duration_cast<std::chrono::nanoseconds>(s.now.time_since_epoch()).count();
                const auto us=[](auto d) { return std::chrono::duration_cast<std::chrono::microseconds>(d).count(); };
                std::fprintf(stderr,"[motion-prepare] before=%llu after=%llu slot=%u result=%s now_ns=%lld "
                    "runway_us=%lld cost_us=%lld observed=%llu required=%llu finish_us=%lld finish_cpu_ticks=%llu\n",
                    (unsigned long long)s.before,(unsigned long long)s.after,s.ordinal,names[static_cast<unsigned>(s.result)],
                    (long long)ns,(long long)us(s.runway),(long long)us(s.cost),
                    (unsigned long long)s.observed,(unsigned long long)s.required,(long long)us(s.finish_wall),
                    (unsigned long long)s.finish_cpu_ticks);
            }
        };
        dump(outside_);
        dump(selected_);
        std::fprintf(stderr,"[motion-prepare-summary] prelude=%zu selected=%zu dropped=%zu\n",
                     outside_.size,selected_.size,outside_.dropped+selected_.dropped);
    }
} preparation_journal;

// DX12 may spend longer in Finish than the entire optional window. This
// lane owns one closed recording (or one result), not the submit worker,
// native renderer, canonical encoder, surface, or any pointer ACK.
struct FinishKey {
    std::uint64_t epoch{},before{},after{};
    PresentationClock::time_point due{},expires{};
    unsigned ordinal{};
    bool operator==(const FinishKey &) const = default;
};
struct FinishCost {
    std::uint64_t pixels{};
    std::size_t work{};
    bool cheaper_than(FinishCost other) const noexcept {
        const auto materially_less=[](auto next,auto previous) {
            return next && previous && next<previous && next<=previous-previous/4;
        };
        return pixels<=other.pixels && work<=other.work &&
            (materially_less(pixels,other.pixels) || materially_less(work,other.work));
    }
};
bool held_reservation_allowed() {
    static const auto setting=os::env("AT1_MOTION_RESERVE_HELD_QA");
    return setting.empty() || setting=="1";
}

bool parallel_finish_enabled(bool exact_held_scene=false) {
    static const auto setting=os::env("AT1_MOTION_PARALLEL_FINISH_QA");
    // Only the certified DX12 held path has both producer pressure
    // gates and an exact intervening-source reservation.
    return setting=="1" || (setting.empty() && exact_held_scene && held_reservation_allowed() &&
        std::strcmp(g_shader_backend,"dx12")==0 && post::mode()==2);
}
class OptionalFinish {
    using Encoder=SceneMotionOutput::Encoder;
    using Commands=SceneMotionOutput::Commands;
    using Receipt=SceneMotionOutput::Receipt;
    static constexpr auto max_chunks=SceneMotionOutput::max_chunks;
    using CommandBatch=std::array<Commands,max_chunks>;
public:
    struct Result {
        SceneMotionOutput::Lease target; // outlives the unsubmitted command buffers
        CommandBatch commands;
        Receipt receipt;
        unsigned count{};
        explicit operator bool() const {return count!=0;}
    };
    ~OptionalFinish() {
        {
            std::lock_guard lock(mutex_);
            stop_=true;
        }
        wake_.notify_all();
        for (auto &worker:workers_) if (worker.joinable()) worker.join();
    }
    unsigned start(bool parallel) {
        const auto count=parallel ? max_chunks : 1u;
        if (count>tried_lanes_) {
            tried_lanes_=count;
            try {
                for (;worker_count_<count;++worker_count_) {
                    const auto lane=worker_count_;
                    workers_[lane]=std::thread([this,lane] { run(lane); });
                }
            } catch (const std::system_error &) { /* fewer workers can still finish one pose */ }
        }
        return std::min(count,worker_count_);
    }
    bool idle() const noexcept { return !occupied_.load(std::memory_order_acquire); }
    bool ready_to_submit(const FinishKey &key) {
        std::lock_guard lock(mutex_);
        return key_==key && ready_ && !cancelled_ && PresentationClock::now()<key.expires;
    }
    bool can_prepare(std::uint64_t epoch,FinishCost cost,PresentationClock::time_point now) {
        std::lock_guard lock(mutex_);
        if (key_.after) return false;
        if (epoch!=overrun_epoch_ || cost.cheaper_than(overrun_cost_)) { misses_=0; retry_={}; }
        return now>=retry_;
    }
    PresentationClock::duration preparation_cost(std::uint64_t epoch,FinishCost cost,
                                                 PresentationClock::time_point now) {
        using namespace std::chrono_literals;
        std::lock_guard lock(mutex_);
        // A cold Finish can exceed the entire lookahead. Age its estimate
        // even when no draw can run to update it. The overrun retry remains
        // a separate gate, including after a fresh estimate is allowed.
        if (measured_at_!=PresentationClock::time_point{} && now-measured_at_>=250ms) {
            measured_at_={};
            measured_={};
        }
        if (cost_epoch_!=epoch || cost.cheaper_than(measured_cost_) || measured_cost_.cheaper_than(cost))
            return 8ms;
        return std::max(PresentationClock::duration(8ms),measured_+500us);
    }
    void enqueue(const FinishKey &key,FinishCost cost,PresentationClock::time_point begin,
                 SceneMotionOutput::Recording recording) {
        // The render owner is the sole producer; the worker can only clear
        // the slot, so can_prepare() reserves it without a wait.
        std::lock_guard lock(mutex_);
        key_=key;
        cost_=cost;
        record_begin_=begin;
        ready_wake_=render_wake;
        receipt_=recording.receipt;
        target_=std::move(recording.target);
        encoders_=std::move(recording.encoders);
        count_=remaining_=recording.count;
        first_finish_={};
        finish_cpu_ticks_=0;
        occupied_.store(true,std::memory_order_release);
        wake_.notify_all();
    }
    Result take(const FinishKey &key) {
        std::lock_guard lock(mutex_);
        if (cancelled_ || key_!=key || !ready_ || PresentationClock::now()>=key.expires) return {};
        key_={};
        ready_=false;
        occupied_.store(false,std::memory_order_release);
        return {std::move(target_),std::move(commands_),std::exchange(receipt_,{}),std::exchange(count_,0u)};
    }
    void missed_record(std::uint64_t epoch,FinishCost cost,PresentationClock::time_point begin,
                       PresentationClock::time_point end) {
        std::lock_guard lock(mutex_);
        note_overrun(epoch,cost,begin,end);
    }
    void submitted() {
        std::lock_guard lock(mutex_);
        misses_=0;
        retry_={};
    }
    void cancel(PresentationClock::time_point now=PresentationClock::time_point::max()) {
        if (idle()) return;
        std::lock_guard lock(mutex_);
        if (!key_.after || cancelled_ || now<key_.expires) return;
        if (ready_) {
            const bool forced=now==PresentationClock::time_point::max();
            const auto at=forced ? PresentationClock::now() : now;
            const auto reason=forced ? PreparationResult::ready_cancelled : PreparationResult::ready_expired;
            preparation_journal.add(reason,key_.before,key_.after,key_.ordinal,at,key_.expires-at,{});
        }
        cancelled_=true;
        wake_.notify_all();
    }
private:
    void note_overrun(std::uint64_t epoch,FinishCost cost,PresentationClock::time_point begin,
                      PresentationClock::time_point end) {
        using namespace std::chrono_literals;
        if (overrun_epoch_!=epoch) { misses_=0; retry_={}; }
        overrun_epoch_=epoch;
        overrun_cost_=cost;
        if (misses_<2) ++misses_;
        if (misses_>=2)
            retry_=end+std::clamp<PresentationClock::duration>((end-begin)*4,50ms,500ms);
    }

    void discard(std::unique_lock<std::mutex> &lock) {
        ready_=false;
        auto commands=std::move(commands_);
        lock.unlock();
        commands={}; // retain the bank and ticket until native disposal completes
        lock.lock();
        target_.reset();
        key_={};
        receipt_={};
        count_=0;
        cancelled_=false;
        occupied_.store(false,std::memory_order_release);
    }

    void run(unsigned lane) {
        std::unique_lock lock(mutex_);
        for (;;) {
            wake_.wait(lock,[&] {return stop_ || encoders_[lane] || (!lane && ready_ && cancelled_);});
            if (!encoders_[lane]) {
                if (!lane && ready_ && (stop_ || cancelled_)) discard(lock);
                if (stop_) return;
                continue;
            }
            const auto key=key_;
            const auto count=count_;
            const bool drop=stop_ || cancelled_ || PresentationClock::now()>=key.expires;
            auto encoder=std::move(encoders_[lane]);
            lock.unlock();
            PresentationClock::time_point began{};
            std::uint64_t cpu_ticks=0;
            Commands command;
            if (!drop) {
                began=PresentationClock::now();
                const LiveStep step{LiveStep::finish,"motion-draw-worker",key.after,count,0};
                const bool trace_finish=trace_selection().count!=0;
                const auto cpu_from=trace_finish ? wt::cpu_ticks() : 0;
                command.reset(at1HalEncoderFinish(encoder.get(),nullptr));
                if (trace_finish && cpu_from) {
                    const auto cpu_to=wt::cpu_ticks();
                    if (cpu_to>=cpu_from) cpu_ticks=cpu_to-cpu_from;
                }
            }
            encoder.reset();
            lock.lock();
            commands_[lane]=std::move(command);
            if (began!=PresentationClock::time_point{} &&
                (first_finish_==PresentationClock::time_point{} || began<first_finish_)) first_finish_=began;
            finish_cpu_ticks_+=cpu_ticks;
            if (--remaining_) continue;

            const auto end=PresentationClock::now();
            const bool complete=std::ranges::all_of(std::span(commands_).first(count),
                                                   [](const auto &item){return bool(item);});
            if (first_finish_!=PresentationClock::time_point{}) {
                if (tail_trace::includes(key.after)) {
                    tail_trace::event("motion-finish",key.after,key.ordinal,
                        std::chrono::duration_cast<std::chrono::nanoseconds>(key.expires.time_since_epoch()).count(),
                        first_finish_,end);
                    tail_trace::event("motion-finish-batch",key.after,count,key.ordinal,first_finish_,end);
                }
                if (cost_epoch_!=key.epoch || cost_.cheaper_than(measured_cost_) || measured_cost_.cheaper_than(cost_))
                    measured_={};
                cost_epoch_=key.epoch;
                measured_cost_=cost_;
                measured_=std::max(measured_*7/8,end-record_begin_);
                measured_at_=end;
                if (end>=key.expires) note_overrun(key.epoch,cost_,first_finish_,end);
                const auto result=end>=key.expires ? PreparationResult::finish_expired
                    : complete && !stop_ && !cancelled_ ? PreparationResult::finish_ready : PreparationResult::finish_cancelled;
                preparation_journal.add(result,key.before,key.after,key.ordinal,end,key.expires-end,end-record_begin_,
                    0,0,end-first_finish_,finish_cpu_ticks_);
            }
            if (complete && !stop_ && !cancelled_ && end<key.expires) {
                ready_=true;
                const auto notify=ready_wake_;
                lock.unlock();
                if (notify) notify();
                lock.lock();
            } else discard(lock);
        }
    }
    std::atomic<bool> occupied_{false};
    std::mutex mutex_;
    std::condition_variable wake_;
    FinishKey key_;
    FinishCost cost_,overrun_cost_,measured_cost_;
    std::uint64_t overrun_epoch_{},cost_epoch_{};
    PresentationClock::time_point record_begin_{},measured_at_{};
    PresentationClock::duration measured_{};
    unsigned misses_{};
    PresentationClock::time_point retry_{};
    Receipt receipt_;
    SceneMotionOutput::Lease target_;
    std::array<Encoder,max_chunks> encoders_;
    CommandBatch commands_;
    std::array<std::thread,max_chunks> workers_;
    PresentationClock::time_point first_finish_{};
    std::uint64_t finish_cpu_ticks_{};
    unsigned worker_count_{},tried_lanes_{},count_{},remaining_{};
    bool stop_{},cancelled_{},ready_{};
    void (*ready_wake_)(){};
} optional_finish;
// Only an immutable native replay may cross this finish-only boundary.
// An authored effect recording retains its existing synchronous owner.
bool async_finish{};
FinishCost right_cost{},record_cost{};
ScheduledMotionSlot early_slot;
FinishKey finish_key(const ScheduledMotionSlot &slot) {
    return {g_live_submissions.epoch,slot.before,slot.after,slot.deadline,slot.expires,slot.ordinal};
}
void trace_ready_queue(PreparationResult reason,std::uint64_t observed=0) {
    if (!trace_selection().count || !early_slot.ordinal ||
        !optional_finish.ready_to_submit(finish_key(early_slot))) return;
    const auto now=PresentationClock::now();
    preparation_journal.add(reason,early_slot.before,early_slot.after,early_slot.ordinal,
                            now,early_slot.expires-now,{},observed);
}
void wake_ready_queue() {
    if (!early_slot.ordinal || PresentationClock::now()>=early_slot.expires ||
        !optional_finish.ready_to_submit(finish_key(early_slot))) return;
    post::request_idle_wake();
    trace_ready_queue(PreparationResult::queue_owner);
}
struct MidpointTurn {
    host_presentation::PairMidpoint plan;
    std::uint64_t after{};
    bool presented{}, yielded{};
} midpoint;
At1HalDevice owner{};
struct Blit {
    RetainedPicture picture{};
    std::unique_ptr<std::remove_pointer_t<At1HalBindGroup>,decltype(&at1HalBindGroupRelease)> group{nullptr,at1HalBindGroupRelease};
    At1HalBindGroup binding() const { return group.get(); }
} left, right, last_interior;
struct HeldPictures {
    std::array<RetainedPicture,::at1::scene_motion::max_held_sources> pictures{};
    std::array<PresentationClock::time_point,::at1::scene_motion::max_held_sources> deadlines() const {
        std::array<PresentationClock::time_point,::at1::scene_motion::max_held_sources> result{};
        for (unsigned i=0;i<pictures.size();++i) result[i]=pictures[i].motion_deadline;
        return result;
    }
    const RetainedPicture *find(std::uint64_t token) const {
        if (token) for (const auto &picture:pictures) if (picture.frame==token) return &picture;
        return nullptr;
    }
    const RetainedPicture *at(PresentationClock::time_point deadline) const {
        const RetainedPicture *latest=nullptr;
        for (const auto &picture:pictures)
            if (picture.frame && picture.motion_deadline<=deadline) latest=&picture;
        return latest;
    }
} held_world;
struct Certificate {
    hw::SceneMotionFrame sealed;
    Blit blit;
    MotionFence fence;
    PresentationClock::time_point produced;
};
std::array<Certificate,delayed_source_capacity> future;
std::size_t future_count{};
SceneMotionOutput::Lease last_interior_target;
std::uint64_t admitted{}, refused{}, shown{}, expired_acquire{};
struct PresentedPose {
    std::uint64_t before,after,held;
    long long deadline_ns,shown_ns;
    unsigned hz,ordinal;
};

void write_presented_pose(const PresentedPose &pose) {
    std::fprintf(stderr,"[motion-output] hz=%u before=%llu after=%llu slot=%u deadline_ns=%lld shown_ns=%lld\n",
        pose.hz,(unsigned long long)pose.before,(unsigned long long)pose.after,pose.ordinal,
        pose.deadline_ns,pose.shown_ns);
    if (pose.held)
        std::fprintf(stderr,"[motion-output] held=%llu before=%llu after=%llu slot=%u deadline_ns=%lld shown_ns=%lld\n",
            (unsigned long long)pose.held,(unsigned long long)pose.before,(unsigned long long)pose.after,pose.ordinal,
            pose.deadline_ns,pose.shown_ns);
}

// Match the source journal's 36,000 transport ticks, with room for five
// intermediate poses per tick on the 360 Hz grid. The render owner writes
// and retires this opt-in journal, including when the submit worker is active.
class PresentedPoseJournal {
    std::array<PresentedPose,180'000> entries_;
    std::size_t size_{};
    bool overflow_{},closed_{};
public:
    void push(const PresentedPose &pose) {
        if (closed_) return;
        if (size_<entries_.size()) entries_[size_++]=pose;
        else overflow_=true;
    }
    void finish() {
        if (closed_) return;
        closed_=true;
        for (const auto &pose:std::span(entries_).first(size_)) write_presented_pose(pose);
        if (overflow_) std::fputs("[motion-output-overflow]\n",stderr);
    }
};
PresentedPoseJournal *presented_pose_journal() {
    if (!host_presentation::source_ack_route()) return nullptr;
    static PresentedPoseJournal journal;
    return &journal;
}
std::uint64_t offered{}, no_candidate{}, seal_refused{};
struct ReceiptTotals {
    std::uint64_t certified{}, paired{}, missed_natural{}, published_late{}, spare_midpoints{};
    enum Turn { offered_turn, cap_blocked, queue_blocked, source_fence, draw_fence, count };
    std::array<std::uint64_t,count> turns{};
    std::uint64_t record_attempted{}, record_expired{}, draw_submitted{}, blit_submitted{};
    void turn(std::uint64_t after,unsigned ordinal,Turn reason) {
        if (after!=last_) { last_=after; seen_={}; }
        if (!(seen_[ordinal-1] & (1u<<reason))) {
            seen_[ordinal-1] |= 1u<<reason;
            ++turns[reason];
        }
    }
private:
    std::uint64_t last_{};
    std::array<unsigned,::at1::scene_motion::max_interior_slots> seen_{};
} totals;

bool trace(std::uint64_t before) {
    // Observability only: never decides whether a pose may render/present.
    return trace_selection().includes(before);
}

std::int64_t ns(PresentationClock::time_point t) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(t.time_since_epoch()).count();
}
PresentationClock::time_point time(std::int64_t n) {
    return PresentationClock::time_point(std::chrono::duration_cast<PresentationClock::duration>(std::chrono::nanoseconds(n)));
}
MotionFence completed() { return {g_live_submissions.epoch,g_live_submissions.completed}; }
void clear() noexcept {
    optional_finish.cancel();
    early_slot={};
    async_finish=false;
    right_cost=record_cost={};
    if (output) output->reset();
    midpoint={};
    recipe.reset();
    request=layout=0;
    left={}; right={}; held_world={}; last_interior={};
    last_interior_target.reset();
    while (future_count) future[--future_count]={};
    g_picture.motion_deadline={};
    for (auto &source:g_delayed_sources) source.picture.motion_deadline={};
}
bool enabled() {
    return g_scheduled_presentation && g_scheduled_window_visible && !g_overlay.on &&
           host_presentation::source_edge.motion_hz() && !g_present_capture.armed();
}
bool held(const RetainedPicture &picture, PresentationClock::time_point now) {
    return picture.motion_deadline!=PresentationClock::time_point{} && now<picture.motion_deadline && enabled() &&
           host_presentation::source_edge.motion_deadline(picture.frame)==picture.motion_deadline;
}
// The immutable source lease and its indexed fence can wait independently of
// the pair on screen. An early C cannot evict still-live A–B output slots.
void stage() {
    if (!recipe) return;
    auto sealed=std::exchange(recipe,std::nullopt);
    if (!enabled() || g_picture.motion_deadline==PresentationClock::time_point{} ||
        !sealed->target || !sealed->continuity || sealed->picture!=g_picture.frame ||
        sealed->picture!=g_live_submissions.seal_frame ||
        !g_scene_texture.group || sealed->target->color()!=g_scene_texture.texture.color ||
        sealed->layout!=sealed->target->layout().generation || future_count==future.size()) {
        ++refused;
        return;
    }
    auto &next=future[future_count++];
    next.sealed=std::move(*sealed);
    next.blit.picture=g_picture;
    at1HalBindGroupAddRef(g_scene_texture.group);
    next.blit.group.reset(g_scene_texture.group);
    next.fence={g_live_submissions.epoch,g_live_submissions.seal_index};
    next.produced=g_live_submissions.seal_produced;
}

void publish() try {
    namespace hp=host_presentation;
    if (!enabled()) return;
    stage();
    while (future_count) {
        const auto observed=PresentationClock::now();
        if (output && output->paired() && held(right.picture,observed)) return;
        auto next=std::move(future.front());
        for (std::size_t i=1;i<future_count;++i) future[i-1]=std::move(future[i]);
        future[--future_count]={};
        auto &sealed=next.sealed;
        const auto &picture=next.blit.picture;
        const auto ledger_front=source_ledger.enabled() ? pending_original_frame() : 0;
        const auto ledger_due=source_ledger.includes(ledger_front)
            ? hp::source_edge.motion_deadline(ledger_front) : PresentationClock::time_point{};
        const auto timing=hp::source_edge.motion_timing(sealed.picture);
        const auto deadline=timing.deadline;
        if (deadline!=picture.motion_deadline || next.fence.epoch!=g_live_submissions.epoch) {
            ++refused;
            continue;
        }
        if (observed>=deadline) ++totals.published_late;
        if (!output || owner!=g_device) {
            output=std::make_unique<SceneMotionOutput>(g_device);
            owner=g_device;
        }
        optional_finish.cancel();
        early_slot={};
        async_finish=sealed.scene && std::strcmp(g_shader_backend,"dx12")==0;
        const auto extent=sealed.target->layout();
        record_cost=right_cost;
        right_cost={std::uint64_t(extent.width)*extent.height,sealed.scene ? sealed.scene->work_units() : 0};
        held_world={};
        last_interior={};
        last_interior_target.reset();
        std::array<::at1::wgpu_scene::HeldWorldSource,::at1::scene_motion::max_held_sources> transport{};
        const auto display=at1::window_ui::display();
        const char *held_proof=nullptr;
        if (sealed.held_world_source) {
            held_proof="transport-gap";
            const auto first=right.picture.frame;
            if (output->right().target && first && sealed.held_world_source>first &&
                sealed.held_world_source-first<=transport.size() && sealed.held_world_source==sealed.picture-1) {
                const RetainedPicture *preceding=&right.picture;
                held_proof=nullptr;
                for (unsigned i=0;i<sealed.held_world_source-first;++i) {
                    const auto *middle=find_retained_source(first+i+1);
                    if (!middle) held_proof="no-retained-transport";
                    else if (middle->held_world_of!=preceding->frame ||
                             middle->held_world_color!=output->right().target->color()) held_proof="world-color";
                    else if (hp::source_edge.motion_deadline(middle->frame)!=middle->motion_deadline) held_proof="transport-deadline";
                    else if (!motion_window_aperture(*preceding,*middle,display)) held_proof="window-layer";
                    if (held_proof) break;
                    transport[i]={middle->frame,ns(middle->motion_deadline),middle->motion_timeline,middle->held_world_color};
                    held_world.pictures[i]=*middle;
                    preceding=middle;
                }
                if (!held_proof && !motion_window_aperture(*preceding,picture,display)) held_proof="window-layer";
            }
            if (held_proof) { transport={};held_world={}; }
            else held_proof="matched";
        }
        const ::at1::wgpu_scene::MotionSource source{sealed.picture,ns(deadline),next.fence,sealed.target,
            ns(next.produced),picture.motion_timeline,transport};
        if (held_proof && trace(source.token)) [[unlikely]] {
            const auto &previous=output->right();
            std::fprintf(stderr,"[motion-transport] before=%llu held=%llu after=%llu proof=%s pending=%llu"
                " host=%lld/%lld/%lld ee=%lld/%lld/%lld epoch=%llu/%llu/%llu non_alias=%u\n",
                (unsigned long long)previous.token,(unsigned long long)sealed.held_world_source,
                (unsigned long long)source.token,held_proof,(unsigned long long)pending_original_frame(),
                (long long)previous.deadline_ns,(long long)transport[0].deadline_ns,(long long)source.deadline_ns,
                (long long)previous.timeline.time_ns,(long long)transport[0].timeline.time_ns,(long long)source.timeline.time_ns,
                (unsigned long long)previous.timeline.epoch,(unsigned long long)transport[0].timeline.epoch,
                (unsigned long long)source.timeline.epoch,unsigned(previous.target && previous.target->disjoint(*source.target)));
        }
        const ::at1::wgpu_scene::AuthoredPose pose{source.token,sealed.continuity,source.timeline.time_ns,source.target->layout(),
            sealed.parts,::at1::wgpu_scene::TargetCoverage::complete};
        // A late B is still an exact left endpoint, but cannot spend its own
        // transport turn on optional matching or allocation.
        const bool link_previous=PresentationClock::now()<deadline;
        const bool certified=sealed.scene ? output->publish(source,std::move(sealed.scene),link_previous) :
            output->publish(source,hw::scene_motion_renderer(),pose,sealed.group,{0,255,255});
        if (!certified) { ++refused; output->reset(); left={}; right={}; continue; }
        ++totals.certified;
        const bool paired=output->paired();
        totals.paired+=paired;
        if (!paired) held_world={};
        const auto hz=hp::source_edge.motion_hz();
        const auto middle_deadlines=held_world.deadlines();
        const auto can_warm=[&] {
            const bool parallel=parallel_finish_enabled(middle_deadlines[0]!=PresentationClock::time_point{});
            return optional_finish.can_prepare(g_live_submissions.epoch,record_cost,PresentationClock::now()) &&
                optional_finish.start(parallel);
        };
        const bool reserve=paired && PresentationClock::now()<deadline && (!async_finish || can_warm());
        const auto published=PresentationClock::now();
        midpoint={};
        const auto &a=output->left();
        const bool shown=paired && g_last_native_source==a.token && right.picture.frame==a.token;
        const bool missed=paired && !hp::nominal_motion_room(hz,right.picture.motion_deadline,deadline,published,
            shown ? g_last_native_shown : right.picture.motion_deadline,middle_deadlines);
        totals.missed_natural+=missed;
        if (missed && reserve && shown && !transport[0] && pending_original_frame()==sealed.picture &&
            motion_window_pair(right.picture,picture,display)) {
            const auto plan=hp::pair_midpoint(hz,timing.nominal_period,time(a.produced_ns),next.produced,
                g_last_native_shown,published,deadline,hp::boundary.deadline());
            if (plan && hp::boundary.spare_before(plan.due,deadline) &&
                output->arm_midpoint(ns(published),ns(plan.due),ns(plan.expires))) {
                midpoint={plan,sealed.picture};
                ++totals.spare_midpoints;
            }
        }
        if (reserve) {
            unsigned ordinals=midpoint.plan ? 1u : 0u;
            if (!midpoint.plan) {
                const auto first=right.picture.motion_deadline;
                const auto show=shown ? g_last_native_shown : first;
                const auto now=std::max(PresentationClock::now(),show);
                unsigned ordinal=0;
                for (;;) {
                    const auto window=hp::motion_window(hz,first,deadline,show,now,ordinal,middle_deadlines);
                    if (!window.ordinal) break;
                    ordinal=window.ordinal;
                    ordinals|=1u<<(ordinal-1);
                }
            }
            const auto warming=ledger_due!=PresentationClock::time_point{}
                ? PresentationClock::now() : PresentationClock::time_point{};
            output->warm_banks(ordinals,completed(),[](At1HalTextureView view) {
                return make_blit_group(view);
            },hw::try_motion_allocation);
            if (warming!=PresentationClock::time_point{})
                source_ledger.record("optional-warm",ledger_front,sealed.picture,ledger_due,ordinals,warming);
        }
        left=std::move(right);
        right=std::move(next.blit);
        ++admitted;
        if (ledger_due!=PresentationClock::time_point{})
            source_ledger.record("optional-publish",ledger_front,sealed.picture,ledger_due,paired,observed);
    }
} catch (const std::bad_alloc &) { ++refused; clear(); }

bool owns_held_source(std::uint64_t token,PresentationClock::time_point now) {
    const auto *middle=held_world.find(token);
    if (!middle || !output || !output->paired() ||
        g_last_native_source!=left.picture.frame || !held(right.picture,now) ||
        !motion_window_pair(left.picture,right.picture,at1::window_ui::display()) ||
        !motion_window_aperture(left.picture,*middle,at1::window_ui::display())) return false;
    // Never rewind a moving world to a transport hold. Before any motion
    // actually shows, offer the exact held original if its first grid turn
    // expired before a composite could be shown.
    namespace hp=host_presentation;
    return last_interior.binding() || now<middle->motion_deadline+
        hp::motion_grid(hp::source_edge.motion_hz());
}

bool reserve_held_source(const ScheduledMotionPair &pair,bool parallel) {
    const auto *middle=held_world.find(pending_original_frame());
    return parallel && held_reservation_allowed() && middle && middle->motion_deadline<pair.after_deadline;
}
} // namespace motion

at1::window_ui::FittedViewport picture_viewport(const std::uint32_t *words) {
    return {static_cast<int>((g_surface_width - words[5]) / 2),
            static_cast<int>((g_surface_height - words[6]) / 2),
            static_cast<int>(words[5]), static_cast<int>(words[6])};
}

bool window_fits_drawable(at1::ui_coordinates::DisplayMetrics display) {
    return at1::ui_coordinates::valid(display) &&
        display.drawable_width==int(g_surface_width) && display.drawable_height==int(g_surface_height);
}

bool motion_window_endpoint(const RetainedPicture &picture,at1::ui_coordinates::DisplayMetrics display) {
    if (!window_fits_drawable(display) || !at1::window_ui::same_display(picture.window.display,display) ||
        picture.window.layers[1] || picture.blit[5]>g_surface_width || picture.blit[6]>g_surface_height ||
        !picture.blit[5] || !picture.blit[6]) return false;
    const auto &hud=picture.window.visible_hud();
    const auto &base=picture.window.encounter_base;
    if (base && (!base->gpu || !base->gpu->group ||
        (hud!=base && hud->packet.owner_epoch!=base->packet.owner_epoch))) return false;
    return !hud || (g_window_pipeline && hud->gpu && hud->gpu->group &&
                    at1::window_ui::hud_fitted_instances(display,picture_viewport(picture.blit)));
}

bool motion_window_aperture(const RetainedPicture &left,const RetainedPicture &right,
                            at1::ui_coordinates::DisplayMetrics display) {
    return motion_window_endpoint(left,display) && motion_window_endpoint(right,display) &&
        left.aspect==right.aspect && left.blit[5]==right.blit[5] && left.blit[6]==right.blit[6];
}

bool motion_window_pair(const RetainedPicture &left,const RetainedPicture &right,
                        at1::ui_coordinates::DisplayMetrics display) {
    if (!motion_window_aperture(left,right,display)) return false;
    const auto &a=left.window.visible_hud(), &b=right.window.visible_hud();
    // Never match or blend payloads. A continuous HUD owner may change them
    // each source; every interior uses the immutable left sample until B.
    return a && b ? a->packet.owner_epoch==b->packet.owner_epoch : !a && !b;
}

WindowReceipts encode_picture(At1HalEncoder enc,At1HalTextureView present_view,const RetainedPicture &picture,
                              const std::uint32_t (&words)[8],At1HalBindGroup retained_group = nullptr,bool canonical = true) {
    wt::Scope s(wt::kRenderPass);
    At1HalRenderPassColorAttachment color = AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    color.view = present_view;
    color.loadOp = At1HalLoadOp_Clear;
    color.storeOp = At1HalStoreOp_Store;
    color.clearValue = At1HalColor{0.0, 0.0, 0.0, 1.0};
    At1HalRenderPassDescriptor rd = AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;
    rd.colorAttachmentCount = 1;
    rd.colorAttachments = &color;
    At1HalRenderPass rp = at1HalEncoderBeginRenderPass(enc, &rd);
    // present() sealed these dimensions with this picture's blit parameters.
    // Never re-read a mutable display preference when encoding its viewport.
    const auto rect=picture_viewport(words);
    at1HalRenderPassSetViewport(rp, static_cast<float>(rect.x), static_cast<float>(rect.y),
                                    static_cast<float>(rect.width), static_cast<float>(rect.height), 0.0f, 1.0f);
    at1HalRenderPassSetPipeline(rp, g_blit);
    at1HalRenderPassSetBindGroup(rp, 0, retained_group ? retained_group :
        g_scene_texture.group, 0, nullptr);
    at1HalRenderPassDraw(rp, 3, 1, 0, 0);
    const auto receipts=encode_window_ui(rp,picture.window,rect,canonical);
    if (canonical && g_overlay.on && g_overlay.group && g_surface_width && g_surface_height) {
        // the panel's own rectangle, cut to the window (a window made smaller than the panel shows its top left part)
        const std::uint32_t ox = std::min(g_overlay.x, g_surface_width - 1), oy = std::min(g_overlay.y, g_surface_height - 1);
        const std::uint32_t ow = std::min(g_overlay.width, g_surface_width - ox), oh = std::min(g_overlay.height, g_surface_height - oy);
        at1HalRenderPassSetScissorRect(rp, 0, 0, g_surface_width, g_surface_height); // independent of the HUD aperture
        at1HalRenderPassSetViewport(rp, static_cast<float>(ox), static_cast<float>(oy), static_cast<float>(ow), static_cast<float>(oh), 0.0f, 1.0f);
        at1HalRenderPassSetPipeline(rp, g_overlay.pipeline);
        at1HalRenderPassSetBindGroup(rp, 0, g_overlay.group, 0, nullptr);
        at1HalRenderPassDraw(rp, 3, 1, 0, 0);
    }
    at1HalRenderPassEnd(rp);
    at1HalRenderPassRelease(rp);
    if (canonical && &picture==&g_picture && g_present_capture.armed())
        g_present_capture.encode(g_device,enc,post::g_present_texture,picture.capture_frame,words,g_video_limits.maxBufferSize);
    return receipts;
}

// Even if the display changed during acquire, finish that drawable with the
// complete original left picture, without a second source/window receipt.
bool encode_motion_picture(At1HalEncoder enc,At1HalTextureView view,
                           const RetainedPicture &left,const RetainedPicture &right,
                           At1HalBindGroup left_group,At1HalBindGroup interior_group,
                           const RetainedPicture *middle=nullptr,WindowReceipts *receipts=nullptr,
                           const motion::Blit *last=nullptr) {
    const auto display=at1::window_ui::display();
    // A verified transport tick can have the only HUD layer in the pair.
    // Its payload is sampled intact at its exact deadline.
    const bool fresh=interior_group && motion_window_pair(left,right,display) &&
        (!middle || motion_window_aperture(left,*middle,display));
    const auto &picture=fresh ? (middle ? *middle : left) : (last ? last->picture : left);
    auto tickets=encode_picture(enc,view,picture,left.blit,fresh ? interior_group : (last ? last->binding() : left_group),
        fresh && middle && receipts);
    if (receipts) *receipts=tickets;
    return fresh;
}

bool can_post() {
    return post::enabled() && !ps2::hitch::on() && !hw::g_memlog;
}

void fill_post_picture(post::Job &j, At1HalTextureView view, std::uint64_t frame) {
    if (view) j.view = view, j.texture = post::g_present_texture;
    j.present_frame = view ? frame : 0;
    j.window_receipts = g_encoded_window_receipts;
    j.source_viewport_matches = !view || g_picture.source_viewport_matches;
    j.side_balloon=view ? g_picture.side_balloon : at1::dialogue_scene::Receipt{};
    j.pointer_geometry=view ? g_picture.pointer_geometry : desktop_input::GeometryReceipt{};
}

void write_blit() {
    if (!post::g_blit_pending) return;
    post::write_picture_uniform(post::g_blit, false);
    post::g_blit_pending = false;
}

// Present an already sealed source. Its scene copy precedes this submit on
// the same queue; pending native recording belongs
// to the next source. Do not stage it or make it share the swapchain command
// buffer, or retire its source and image leases here.
void submit_retained_picture(At1HalTextureView view,std::uint64_t frame,const RetainedPicture &picture,
                             At1HalBindGroup retained_group) {
    // The caller owns the last handoff and admitted this slot before
    // acquire. Never wait on a GPU submission while holding its surface image.
    require_live_device();
    // This job writes the swapchain/UI and optionally the host capture.
    // Presenting retains the source surface and its readback leases.
    const bool async = can_post() && !hw::scene_pending();
    const bool post_blit = async && post::mode() == 1;
    if (!post_blit) write_blit();
    At1HalEncoder enc;
    {
        wt::Scope s(wt::kEncoder);
        enc = at1HalBeginEncoding(g_device, nullptr);
    }
    g_encoded_window_receipts=encode_picture(enc,view,picture,post::g_blit,retained_group);
    if (wt::g_on) ++wt::g_submits;
    ++g_submits;
    post::g_presented_async = async;
    if (async) {
        auto &j = post::slot();
        j.enc = enc;

        j.hse_submission = 0;
        j.motion_seal = 0;
        j.trace_route = "retained-post";
        j.trace_frame = picture.frame;
        j.trace_commands = 0;
        j.measure = j.writes = false;
        j.blit = post_blit && post::g_blit_pending;
        if (j.blit) std::memcpy(j.blit_words, post::g_blit, sizeof post::g_blit), post::g_blit_pending = false;
        fill_post_picture(j, view, frame);
        if (&picture!=&g_picture) {
            j.source_viewport_matches=picture.source_viewport_matches;
            j.side_balloon=picture.side_balloon;
            j.pointer_geometry=picture.pointer_geometry;
        }
        post::go();
        return;
    }
    At1HalCommandBuffer cmd;
    {
        const LiveStep step{LiveStep::finish, "retained", picture.frame, 0, g_live_submissions.size};
        wt::Scope s(wt::kFinish);
        cmd = at1HalEncoderFinish(enc, nullptr);
    }
    {
        wt::Scope s(wt::kSubmit);
        g_live_submissions.submit(cmd, "retained", picture.frame);
        at1HalCommandBufferRelease(cmd);
        at1HalEncoderRelease(enc);
    }
    hw::memlog_tick(g_device, g_queue, frame_count());
    // The inline caller polls after completing the acquired surface image.
}

// Opt-in CPU wall-clock census for at most three adjacent GS source markers.
// Keep AT1_RENDER_TAIL_TRACE off for an uncontaminated scene span: its
// per-call stderr writes are outside the existing scene-render-passes timer.
struct EncodeFrontierTrace {
    using Clock = tail_trace::Clock;
    enum Phase { scene, rgb24, proof, export_planes, dispatch, publish, suffix, phase_count };
    static bool admit(std::uint64_t frame) {
        static const auto range = [] {
            std::array<std::uint64_t,2> value{};
            const char *env = std::getenv("AT1_GPU_FRONTIER_TRACE");
            if (!env) return value;
            const std::string_view text(env);
            const auto colon = text.find(':');
            if (colon == text.npos) return value;
            const auto parse = [](std::string_view part, std::uint64_t &out) {
                const auto [end, ec] = std::from_chars(part.data(),part.data()+part.size(),out);
                return ec==std::errc{} && end==part.data()+part.size();
            };
            std::uint64_t first{}, last{};
            if (parse(text.substr(0,colon),first) && parse(text.substr(colon+1),last) &&
                first && last>=first && last-first<=2) return std::array{first,last};
            return value;
        }();
        if (!range[0] || frame<range[0] || frame>range[1]) return false;
        // The last source marker can remain current during idle or transfer
        // flushes. Bound samples per marker, not just the marker range.
        static std::array<unsigned,3> admitted{}; // render owner
        auto &count = admitted[frame-range[0]];
        if (count==8) return false;
        ++count;
        return true;
    }
    static long long ns(Clock::duration span) {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(span).count();
    }
    struct Sample { Clock::duration wall{}; unsigned calls{}; };
    struct Scope {
        Sample *sample;
        Clock::time_point begin;
        Scope(EncodeFrontierTrace *trace, Phase phase)
            : sample(trace ? &trace->phases[phase] : nullptr), begin(sample ? Clock::now() : Clock::time_point{}) {}
        ~Scope() {
            if (sample) { sample->wall+=Clock::now()-begin; ++sample->calls; }
        }
        Scope(const Scope &)=delete;
    };
    std::uint64_t frame, serial;
    Clock::time_point begin{}, end{};
    bool async{};
    std::array<Sample,phase_count> phases{};
    std::array<unsigned,kPipelines> records{}, transfers{}, exports{};
    EncodeFrontierTrace(std::uint64_t frame_, std::uint64_t serial_) : frame(frame_), serial(serial_) {}
    ~EncodeFrontierTrace() {
        // This runs after the final encoder was handed off/submitted. The
        // measured phases never write diagnostic output themselves.
        if (end==Clock::time_point{}) return;
        const auto t = [&](Phase phase){ return ns(phases[phase].wall); };
        const auto n = [&](Phase phase){ return phases[phase].calls; };
        const auto wall = ns(end-begin);
        std::fprintf(stderr,
            "[at1-gpu-frontier] frame=%llu serial=%llu begin=%lld end=%lld async=%u "
            "scene_ns=%lld scene_calls=%u "
            "rgb24_ns=%lld rgb24_calls=%u proof_ns=%lld export_ns=%lld dispatch_ns=%lld publish_ns=%lld suffix_ns=%lld other_ns=%lld "
            "records=%u,%u,%u,%u,%u,%u,%u,%u xfers=%u,%u,%u,%u,%u,%u,%u,%u exports=%u,%u,%u,%u,%u,%u,%u,%u\n",
            static_cast<unsigned long long>(frame),static_cast<unsigned long long>(serial),
            ns(begin.time_since_epoch()),ns(end.time_since_epoch()),unsigned(async),
            t(scene),n(scene),
            t(rgb24),n(rgb24),t(proof),t(export_planes),t(dispatch),t(publish),t(suffix),
            wall-t(scene)-t(rgb24)-t(proof)-t(export_planes)-t(dispatch)-t(publish)-t(suffix),
            records[0],records[1],records[2],records[3],records[4],records[5],records[6],records[7],
            transfers[0],transfers[1],transfers[2],transfers[3],transfers[4],transfers[5],transfers[6],transfers[7],
            exports[0],exports[1],exports[2],exports[3],exports[4],exports[5],exports[6],exports[7]);
    }
};

void submit(At1HalTextureView present_view, std::uint64_t present_frame) {
    const GifWork::Scope sample(GifWork::submit);
    require_live_device();
    if (g_commands.empty() && !present_view
        && !hw::scene_pending()
        ) {
        post::g_blit_pending = false;
        return;
    }
    auto *const gif_work = GifWork::active;
    const auto trace_frame = tail_trace::range().first ? tail_trace::source_frame : LiveStep::threshold_ms() ? frame_count() : 0;
    const tail_trace::Scope source_submit("host-submit",trace_frame,g_commands.size(),present_view != nullptr);
    if (gif_work) {
        ++gif_work->submits;
    }
    // The prior worker owns its command buffer and its own arena/records
    // (swapped into Job in mode 1). Prepare this source's CPU stream before
    // waiting; shared GPU buffers and indexed admission still follow drain.
    {
        const tail_trace::Scope prepare("source-cpu-prepare",trace_frame,g_commands.size(),0);
        place_shapes();
        if(at1_scene_provenance::enabled.load(std::memory_order_relaxed))
            at1_scene_provenance::gpu_capture(g_serial,g_commands,g_param_records,
                std::span<const std::uint32_t>(g_arena.data(),g_arena.size()),
                std::span<const std::uint32_t>(g_shapes.words.data(),g_shapes.begin),
                [](const Command &c){return c.pipeline==kSceneDraw;});
    }
    {
        const GifWork::Scope sample(GifWork::drain);

        post::drain(); // reuse shared GPU command and surface state only after handoff
    }
    { // before cache/arena writes, encoder creation, or post handoff
        const GifWork::Scope sample(GifWork::fence);
        g_live_submissions.admit("source", trace_frame);
    }
    cache_flush_writes();
    const auto prepare_hse = [](bool profile_only) {
        return hse::raster_count && hse::raster_prepare(g_serial,g_commands,g_param_records,
            {g_arena.data(),g_arena.size()},{g_shapes.words.data(),g_shapes.begin},g_shapes.size(),
            [](const Command &c){return c.pipeline==kSceneDraw;},profile_only);
    };
    if (!present_view) post::g_blit_pending = false; // the sealed tuple lives in g_picture, not in the GPU uniform
    bool card_work;
    {
        const GifWork::Scope detail(GifWork::buffer);
        ensure_capacity();
        card_work = hw::scene_pending();
        if (card_work) hw::scene_prepare(g_data, [](std::uint32_t index) {
            // Cross an ordinary canonical dispatch only at the exact index
            // of a mirror certified by the scene owner. Replaced commands and
            // aliased snapshots can have their own native side effects.
            if(index>=g_commands.size())return hw::SceneCommand::barrier;
            const auto &cmd = g_commands[index];
            if (cmd.pipeline != kSceneDraw || cmd.mip) return hw::SceneCommand::barrier;
            const auto &p = g_param_records[cmd.param];
            return p[5]==p[6] ? hw::SceneCommand::raster : hw::SceneCommand::frozen_raster;
        }, g_param_records);
    }
    if (ps2::hitch::on()) {
        for (const Command &c : g_commands) {
            ++g_hitch_now.commands[c.pipeline];
            g_hitch_now.groups[c.pipeline] += static_cast<std::uint64_t>(c.x) * c.y;
        }
        g_hitch_now.arena_bytes += g_arena.size() * 4;
        ++g_hitch_now.submits;
        if (gif_work) {
            gif_work->arena_bytes += g_arena.size()*4;
            gif_work->commands += g_commands.size();
        }
    }
    // the submit thread takes the writes, finish, submit and present (post above); a present only with its surface texture (present())
    const bool async = can_post() && (!present_view || post::g_present_texture);

    post::g_presented_async = false;
    const bool post_writes = async && post::mode() == 1;
    const bool post_blit = post::g_blit_pending && post_writes && present_view;
    std::optional<EncodeFrontierTrace> frontier;
    const auto source = tail_trace::source_frame;
    if (EncodeFrontierTrace::admit(source)) frontier.emplace(source,g_serial);
    auto *const trace = frontier ? &*frontier : nullptr;
    unsigned world_field_tag = 0;
    if (!post_blit) write_blit();  // first, as present() did before
    if (!post_writes) {
        const GifWork::Scope detail(GifWork::buffer);
        upload_data();
        wt::write(g_queue, g_params, 0, g_param_records.data(), g_param_records.size() * kParamStride);
    }
    if (g_query_ready) {
        wt::Scope s(wt::kCopy);
        const void *mapped = at1HalBufferGetConstMappedRange(g_query_read, 0, 16);
        if (mapped) {
            std::uint64_t t[2];
            std::memcpy(t, mapped, sizeof t);
            if (t[1] > t[0]) {
                // HAL resolves native timestamp ticks. Convert once on the
                // CPU instead of inserting Core's GPU conversion dispatch.
                g_measured_ns += static_cast<std::uint64_t>(
                    static_cast<double>(t[1] - t[0]) * at1HalQueueGetTimestampPeriod(g_queue));
                ++g_measured;
            }
        }
        at1HalBufferUnmap(g_query_read);
        g_query_ready = g_query_pending = false;
    }
    const bool measure=g_timestamps && !g_query_pending && card_work;
    if (wt::g_on) ++wt::g_submits;
    At1HalEncoder enc;
    std::optional<GifWork::Scope> encoding;
    if (gif_work) encoding.emplace(GifWork::encode);
    {
        wt::Scope s(wt::kEncoder);
        enc = at1HalBeginEncoding(g_device, nullptr);
    }
    const auto resident_skipped=encode_resident_textures(enc);
    const auto tail_encode_from = tail_trace::includes(trace_frame) ? tail_trace::Clock::now() : tail_trace::Clock::time_point{};
    if (trace) { trace->async=async; trace->begin=EncodeFrontierTrace::Clock::now(); }
    ++g_submits;
    if(card_work)++g_total_passes;
    const auto hse_submission=prepare_hse(false)?g_serial:0;
    const auto scene_begin=trace ? EncodeFrontierTrace::Clock::now() : EncodeFrontierTrace::Clock::time_point{};
    if(measure)at1HalEncoderWriteTimestamp(enc,g_queries,0);
    if(card_work) {
        auto pass=hw::scene_encode(enc,~0u,nullptr,g_group,&world_field_tag);
        if(pass) {at1HalComputePassEnd(pass);at1HalComputePassRelease(pass);}
    }
    if(measure) {
        at1HalEncoderWriteTimestamp(enc,g_queries,1);
        at1HalEncoderResolveQuerySet(enc,g_queries,0,2,g_query_read,0);
    }
    for(const auto &command:g_commands) {
        ++g_dispatches[command.pipeline];
        if(trace)++trace->records[command.pipeline];
    }
    if(trace) {trace->phases[EncodeFrontierTrace::scene].wall=EncodeFrontierTrace::Clock::now()-scene_begin;trace->phases[EncodeFrontierTrace::scene].calls=1;}
    const auto suffix_begin=trace ? EncodeFrontierTrace::Clock::now() : EncodeFrontierTrace::Clock::time_point{};
    std::uint64_t motion_seal{};
    if(const auto requested=std::exchange(motion::request,0)) {
        if(card_work)motion::recipe=hw::take_scene_motion(requested,motion::layout);
        if(motion::recipe)motion_seal=requested;
        else {++motion::refused;++motion::seal_refused;g_picture.motion_deadline={};}
    }
    g_encoded_window_receipts=present_view ? encode_picture(enc,present_view,g_picture,post::g_blit) : WindowReceipts{};
    if (trace)
        trace->phases[EncodeFrontierTrace::suffix].wall=EncodeFrontierTrace::Clock::now()-suffix_begin
;
    if (trace) trace->end=EncodeFrontierTrace::Clock::now();
    if (tail_encode_from != tail_trace::Clock::time_point{}) {
        const auto end=tail_trace::Clock::now();
        tail_trace::event("host-encode",trace_frame,g_commands.size(),card_work,tail_encode_from,end);
    }
    encoding.reset();
    if (async) {
        // All native passes have ended. Their encoder owns the WGPU refs;
        // clear only the recording owner's book-keeping and user refs here.
        // The next submit drains this job before writing shared GPU buffers.
        if (card_work) hw::scene_submitted();
        post::Job &j = post::slot();
        j.enc = enc;
        j.trace_route = card_work ? "source-scene-post" : "source-post";
        j.trace_frame = trace_frame;
        j.trace_commands = g_commands.size();
        j.frontier_frame = trace ? trace->frame : 0;
        j.frontier_serial = trace ? trace->serial : 0;
        j.hse_submission=hse_submission;
        j.motion_seal=motion_seal;

        j.measure = measure;
        j.data = g_data;
        j.params = g_params;
        fill_post_picture(j, present_view, present_frame);
        j.writes = post_writes;
        j.blit = post_blit;
        if (post_blit) std::memcpy(j.blit_words, post::g_blit, sizeof post::g_blit), post::g_blit_pending = false;
        if (post_writes) {
        if (wt::g_on) wt::g_bytes += g_arena.size() * 4 - resident_skipped +
            g_param_records.size() * kParamStride;
        // the frame's words go with the job and the drawing thread goes on with the job's emptied ones from last time
        std::swap(j.arena, g_arena);
        j.resident_transfers.swap(g_texture_resident.transfers);
        std::swap(j.records, g_param_records);
        }
        if (measure) g_query_pending = true;
        post::go();
        post::g_presented_async = present_view != nullptr;
    } else {

    At1HalCommandBuffer cmd;
    {
        const LiveStep step{LiveStep::finish, "source", trace_frame, g_commands.size(), g_live_submissions.size};
        const GifWork::Scope detail(GifWork::finish);
        wt::Scope s(wt::kFinish);
        cmd = at1HalEncoderFinish(enc, nullptr);
    }
    {
        const GifWork::Scope detail(GifWork::queue);
        wt::Scope s(wt::kSubmit);
        require_live_device();
        g_live_submissions.submit(cmd, "source", trace_frame, g_commands.size(), motion_seal);
        hse_submitted(hse_submission);

    }
    {
        const GifWork::Scope detail(GifWork::release);
        wt::Scope s(wt::kSubmit);  // the releases belong to the submit's cost (wgpu frees the recorded commands here)
        at1HalCommandBufferRelease(cmd);
        at1HalEncoderRelease(enc);
    }

    if (wt::g_on) --wt::g_calls[wt::kSubmit];
    if (card_work) hw::scene_submitted();
    hw::memlog_tick(g_device, g_queue, frame_count());  // PS2_GPU_MEMLOG=<n>
    if (measure) {
        wt::Scope s(wt::kCopy);
        g_query_pending = true;
        At1HalBufferMapCallbackInfo cb = AT1_HAL_BUFFER_MAP_CALLBACK_INFO_INIT;
        cb.callback = query_mapped;
        at1HalBufferMapAsync(g_query_read, At1HalMapMode_Read, 0, 16, cb);
    }
    if (!present_view) {
        const GifWork::Scope detail(GifWork::poll);
        wt::Scope s(wt::kPoll);
        g_live_submissions.poll();
    }
    }
    g_commands.clear();
    ++g_serial;
    g_param_records.clear();
    g_arena.clear();
    g_texture_resident.finish_submit();
    g_shapes.restart();
}

// The highest mip level the mipmap words `mip` (make_mip) let a pixel read: 0 when only the base texture is read. With LCM = 1 the level of
// detail is K alone, so at most the level after floor(K) is reached (the *_MIPMAP_LINEAR blend); K <= 0 magnifies (level 0).
std::uint32_t mip_top_of(const std::uint32_t *mip) {
    if (!mip[0]) return 0;
    const std::uint32_t mxl = (mip[0] >> 1) & 7u, mmin = (mip[0] >> 5) & 7u;
    if (mxl == 0 || mmin < 2) return 0;
    if (mip[0] & 1u) {
        const float lod = static_cast<float>(static_cast<std::int32_t>(((mip[0] >> 16) & 0xFFFu) << 20) >> 20) / 16.0f;
        if (lod <= 0.0f) return 0;
        return std::min(static_cast<std::uint32_t>(std::floor(lod)) + 1u, mxl);
    }
    return mxl;
}

static std::uint32_t scissor_pair(std::uint64_t pair) {
    return static_cast<std::uint32_t>(pair)&0x07ff07ffu;
}

std::uint32_t make_setup(const State &st, std::uint64_t attr, std::uint32_t *w, const Context *material = nullptr) {
    const Context &c = material ? *material : st.ctx[(attr >> 9) & 1u];
    std::uint32_t flags = 0;
    if (attr & 0x8u) flags |= 1u;
    if (attr & 0x10u) flags |= 2u;
    if (attr & 0x20u) flags |= 4u;
    if (attr & 0x40u) flags |= 8u;
    if (attr & 0x100u) flags |= 16u;
    if ((c.zbuf >> 32) & 1u) flags |= 32u;
    if (c.test & 1u) flags |= 64u;
    if ((c.test >> 14) & 1u) flags |= 128u;
    if ((c.test >> 15) & 1u) flags |= 256u;
    if ((c.test >> 16) & 1u) flags |= 512u;
    if (st.pabe & 1u) flags |= 1024u;
    if (st.colclamp & 1u) flags |= 2048u;
    if (c.fba & 1u) flags |= 4096u;
    if ((c.tex0 >> 34) & 1u) flags |= 8192u;
    if ((c.tex1 >> 5) & 1u) flags |= 16384u;
    if ((st.texa >> 15) & 1u) flags |= 32768u;
    if (st.dthe & 1u) flags |= 65536u;
    const std::uint32_t zpsm = 0x30u | (static_cast<std::uint32_t>(c.zbuf >> 24) & 0xFu);
    w[0] = flags;
    w[1] = (static_cast<std::uint32_t>(c.frame) & 0x1FFu) * 32u;
    w[2] = static_cast<std::uint32_t>(c.frame >> 16) & 0x3Fu;
    w[3] = static_cast<std::uint32_t>(c.frame >> 24) & 0x3Fu;
    w[4] = static_cast<std::uint32_t>(c.frame >> 32);
    w[5] = (static_cast<std::uint32_t>(c.zbuf) & 0x1FFu) * 32u;
    w[6] = zpsm;
    w[7] = (static_cast<std::uint32_t>(c.test >> 1) & 7u) | ((static_cast<std::uint32_t>(c.test >> 12) & 3u) << 4) |
           ((static_cast<std::uint32_t>(c.test >> 17) & 3u) << 8) | ((static_cast<std::uint32_t>(c.alpha) & 0xFFu) << 12) |
           ((static_cast<std::uint32_t>(c.tex0 >> 35) & 3u) << 20) | ((static_cast<std::uint32_t>(c.clamp) & 0xFu) << 24) |
           ((static_cast<std::uint32_t>(st.scanmsk) & 3u) << 28);
    w[8] = static_cast<std::uint32_t>(c.test >> 4) & 0xFFu;
    w[9] = static_cast<std::uint32_t>(c.alpha >> 32) & 0xFFu;
    // The native material keeps all sixteen signed DIMX cells with the
    // original AREF/FIX bytes. Each register nibble contributes three bits.
    if (st.dthe & 1u)
        for (unsigned cell=0;cell<16;++cell)
            w[8+cell/8] |= std::uint32_t((st.dimx>>(cell*4))&7u) << (8+(cell%8)*3);
    w[10] = scissor_pair(c.scissor);
    w[11] = scissor_pair(c.scissor>>32);
    w[12] = static_cast<std::uint32_t>(c.tex0) & 0x3FFFu;
    w[13] = static_cast<std::uint32_t>(c.tex0 >> 14) & 0x3Fu;
    w[14] = static_cast<std::uint32_t>(c.tex0 >> 20) & 0x3Fu;
    w[15] = std::min<std::uint32_t>(static_cast<std::uint32_t>(c.tex0 >> 26) & 0xFu, 10u) | (std::min<std::uint32_t>(static_cast<std::uint32_t>(c.tex0 >> 30) & 0xFu, 10u) << 8);
    w[16] = static_cast<std::uint32_t>(c.tex0 >> 51) & 0xFu;
    w[17] = static_cast<std::uint32_t>(c.tex0 >> 56) & 0x1Fu;
    w[18] = (static_cast<std::uint32_t>(c.clamp >> 4) & 0x3FFu) | ((static_cast<std::uint32_t>(c.clamp >> 14) & 0x3FFu) << 16);
    w[19] = (static_cast<std::uint32_t>(c.clamp >> 24) & 0x3FFu) | ((static_cast<std::uint32_t>(c.clamp >> 34) & 0x3FFu) << 16);
    w[20] = (static_cast<std::uint32_t>(st.texa) & 0xFFu) | ((static_cast<std::uint32_t>(st.texa >> 32) & 0xFFu) << 8);
    w[21] = static_cast<std::uint32_t>(st.fogcol) & 0xFFFFFFu;
    w[22] = 0;
    w[23] = z_max(zpsm);
    w[24] = 0xFFFFFFFFu;
    return flags;
}

// The mipmap words of a setup (docs/mipmap.md), kept out of the 40 setup words: [0] is 0 when the texture
// is sampled as before (one level and the same filter for magnification and reduction), else bit 31 plus TEX1's LCM (bit 0), MXL (bits 1-3,
// at most 6), MMAG (4), MMIN (5-7), L (8-9) and K (16-27, signed 7.4); [1..6] base pointer | buffer width << 14 of levels 1 to 6 (mip_levels).
// Returns the highest level a pixel can read: 0 when only the base texture is read.
std::uint32_t make_mip(const State &st, std::uint64_t attr, std::uint32_t *m, const Context *material = nullptr) {
    std::fill(m, m + kMipWords, 0u);
    static const bool off = std::getenv("PS2_MIPMAP") && std::getenv("PS2_MIPMAP")[0] == '0';  // PS2_MIPMAP=0: level 0 and MMAG's filter, as before (an A/B aid)
    if (!(attr & 0x10u) || off) return 0;
    const Context &c = material ? *material : st.ctx[(attr >> 9) & 1u];
    const std::uint32_t lcm = c.tex1 & 1u, mxl = std::min<std::uint32_t>(static_cast<std::uint32_t>(c.tex1 >> 2) & 7u, 6u), mmag = static_cast<std::uint32_t>(c.tex1 >> 5) & 1u;
    const std::uint32_t mmin = static_cast<std::uint32_t>(c.tex1 >> 6) & 7u, l = static_cast<std::uint32_t>(c.tex1 >> 19) & 3u, kraw = static_cast<std::uint32_t>(c.tex1 >> 32) & 0xFFFu;
    const bool min_linear = mmin == 1 || mmin >= 4, levels = mxl > 0 && mmin >= 2;
    if (mmag == (min_linear ? 1u : 0u) && !levels) return 0;
    m[0] = 0x80000000u | lcm | (mxl << 1) | (mmag << 4) | (mmin << 5) | (l << 8) | (kraw << 16);
    return mip_top_of(m);
}

// The bytes the mip levels 1 to `top` of a setup span (the base texture is cache.tex, the region of setup words 12 to 14).
// The smallest and largest texel position (u0, v0, u1, v1, in texels, before any wrap mode) that the corners of a shape name; false when they cannot be said.
bool texel_extent(const std::uint32_t *setup, const Vertex *v, int count, std::uint32_t prim, bool fst, float &u0, float &v0, float &u1, float &v1) {
    const int tw = 1 << (setup[15] & 0xFFu), th = 1 << (setup[15] >> 8);
    u0 = v0 = 1e30f;
    u1 = v1 = -1e30f;
    for (int i = 0; i < count; ++i) {
        float u, t;
        if (fst) {
            u = static_cast<float>(v[i].u) / 16.0f;
            t = static_cast<float>(v[i].v) / 16.0f;
        } else {
            const float q = prim == 6 ? v[count - 1].q : v[i].q;
            if (!(q > 0.0f) || !(v[0].q > 0.0f) || !(v[count - 1].q > 0.0f)) return false;
            u = v[i].s / q * static_cast<float>(tw);
            t = v[i].t / q * static_cast<float>(th);
        }
        if (!std::isfinite(u) || !std::isfinite(t)) return false;
        u0 = std::min(u0, u);
        u1 = std::max(u1, u);
        v0 = std::min(v0, t);
        v1 = std::max(v1, t);
    }
    return true;
}

bool texel_rect(const std::uint32_t *setup, const Vertex *v, int count, std::uint32_t prim, bool fst, int rect[4]) {
    const int tw = 1 << (setup[15] & 0xFFu), th = 1 << (setup[15] >> 8);
    float u0, v0, u1, v1;
    if (!texel_extent(setup, v, count, prim, fst, u0, v0, u1, v1)) return false;
    const auto axis = [](std::uint32_t mode, float lo, float hi, int size, std::uint32_t clamp, int &a, int &b) {
        a = static_cast<int>(std::floor(lo)) - 1;
        b = static_cast<int>(std::ceil(hi)) + 1;
        switch (mode) {
        case 0:
            if (a < 0 || b >= size) {
                a = 0;
                b = size - 1;
            }
            return true;
        case 1:
            a = std::clamp(a, 0, size - 1);
            b = std::clamp(b, 0, size - 1);
            return true;
        case 2: {
            const int minv = static_cast<int>(clamp & 0x3FFu), maxv = static_cast<int>(clamp >> 16);
            a = std::clamp(a, minv, std::max(minv, maxv));
            b = std::clamp(b, minv, std::max(minv, maxv));
            return true;
        }
        default: return false;
        }
    };
    int ua, ub, va, vb;
    if (!axis((setup[7] >> 24) & 3u, u0, u1, tw, setup[18], ua, ub) || !axis((setup[7] >> 26) & 3u, v0, v1, th, setup[19], va, vb)) return false;
    rect[0] = std::max(ua, 0);
    rect[1] = std::max(va, 0);
    rect[2] = std::max(ub, 0);
    rect[3] = std::max(vb, 0);
    return true;
}

bool shares_frame(const std::uint32_t *setup, const Batch &b) {
    const auto wide = [](std::uint32_t psm) { return psm == PSMCT32 || psm == PSMCT24 || psm == PSMT8H || psm == PSMT4HL || psm == PSMT4HH; };
    return setup[12] == b.fbp && setup[13] == b.fbw && (setup[14] == b.fpsm || (wide(setup[14]) && wide(b.fpsm)));
}

bool drawn_under(const Batch &b, const int rect[4]) {
    const auto hits = [&](int x0, int y0, int x1, int y1) { return rect[0] <= x1 && x0 <= rect[2] && rect[1] <= y1 && y0 <= rect[3]; };
    const std::size_t prims = b.prims.size() / kPrimWords;
    if (prims > 64) return hits(b.minx, b.miny, b.maxx, b.maxy);
    for (std::size_t i = 0; i < prims; ++i) {
        const std::uint32_t lo = b.prims.data()[i * kPrimWords + 2], hi = b.prims.data()[i * kPrimWords + 3];
        if (hits(static_cast<int>(lo & 0xFFFFu), static_cast<int>(lo >> 16), static_cast<int>(hi & 0xFFFFu), static_cast<int>(hi >> 16))) return true;
    }
    return false;
}

// PS2_EXACT_SELFTEST=1 (any program will do, no disc: docs/mgs3.md, "Checking the word sets"): runs sprite_taps and exact_clear on random sprites in 32-bit colour against a
// look at every pixel, the way the draw program samples (the float arithmetic of shade_at with and without a fused multiply-add, every sub-sample of the pixel, every tap of
// the bilinear filter, the wrap modes) and the addresses of ps2::gs::address32, which this code does not share. A sprite that the word sets let join although a pixel reads a word
// an earlier sprite of the batch wrote, or a tap outside the range sprite_taps gives, is a failure; a sprite kept out without a shared word is only counted.
void attrs(std::uint32_t *rec, int n, const Vertex &v, bool fst, const Vertex *color) {
    const Vertex &c = color ? *color : v;
    rec[12 + n] = c.r | (static_cast<std::uint32_t>(c.g) << 8) | (static_cast<std::uint32_t>(c.b) << 16) | (static_cast<std::uint32_t>(c.a) << 24);
    rec[15 + n * 3] = f2u(fst ? static_cast<float>(v.u) : v.s);
    rec[16 + n * 3] = f2u(fst ? static_cast<float>(v.v) : v.t);
    rec[17 + n * 3] = f2u(fst ? 1.0f : v.q);
    rec[11] |= static_cast<std::uint32_t>(v.f) << (8 * n);
}

}

Mode g_current_mode = Mode::off;

#ifdef _WIN32
extern "C" unsigned long __stdcall GetModuleFileNameW(void *module, wchar_t *name, unsigned long size);
#endif

// The full path of dxcompiler.dll when it and dxil.dll sit next to the program (scripts/fetch_dxc.sh, copied by CMake), else "".
// PS2_DX12_COMPILER=fxc leaves DXC out, =dxc says so when it cannot be used; unset: DXC when the two files are there.
static std::string find_dxc() {
#ifdef _WIN32
    const std::string want = [] {
        std::string v = os::env("PS2_DX12_COMPILER");
        for (char &c : v) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return v;
    }();
    if (!want.empty() && want != "fxc" && want != "dxc") std::fprintf(stderr, "[gpu] PS2_DX12_COMPILER=%s is not fxc or dxc: ignored\n", want.c_str());
    if (want == "fxc") return {};
    wchar_t buf[1024] = {};
    const unsigned long n = GetModuleFileNameW(nullptr, buf, 1024);
    if (n == 0 || n >= 1024) return {};
    const std::filesystem::path dir = std::filesystem::path(std::wstring(buf, n)).parent_path();
    std::error_code ec;
    if (std::filesystem::exists(dir / "dxcompiler.dll", ec) && std::filesystem::exists(dir / "dxil.dll", ec)) return os::utf8(dir / "dxcompiler.dll");
    if (want == "dxc") std::fprintf(stderr, "[gpu] PS2_DX12_COMPILER=dxc: dxcompiler.dll and dxil.dll are not next to the program (scripts/fetch_dxc.sh): DXC unavailable\n");
#endif
    return {};
}

// A private build can ship a project-owned, immutable bytecode table. This is
// still DXC on DX12: a table miss compiles with the original SDK, and a helper
// which cannot load is tried again with the named vendor DLL before FXC.
static std::string qualified_dxc(const std::string &vendor) {
#ifdef _WIN32
    if (!vendor.empty() && os::env("AT1_DXC_PRECOMPILED_QUALIFY") == "1") {
        const auto path = os::path(vendor).parent_path() / "at1-dxc-precompiled.dll";
        std::error_code error;
        if (std::filesystem::is_regular_file(std::filesystem::symlink_status(path, error)))
            return os::utf8(path);
        std::fprintf(stderr, "[at1-dxc-pack] status=helper-unavailable; using vendor DXC\n");
    }
#else
    (void)vendor;
#endif
    return {};
}

static const char *g_dx12_compiler = nullptr;  // "DXC" or "FXC" once Direct3D 12 is open

struct BackendTry {
    std::uint32_t backends;
    const char *name;
};

// Keep the routing rule CPU-testable. Vulkan emits SPIR-V directly, avoiding the
// HLSL -> FXC/DXC compile at every process start. This is not a disk cache: the
// HAL adapter currently creates pipelines without an application disk cache.
// Driver-internal caches, if any, are not an application contract.
static bool backend_order(std::string requested, bool windows, std::vector<BackendTry> &order) {
    order.clear();
    for (char &c : requested) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (requested == "vulkan") order.push_back({At1HalInstanceBackend_Vulkan, "Vulkan"});
    else if (requested == "dx12" || requested == "d3d12") order.push_back({At1HalInstanceBackend_DX12, "Direct3D 12"});
    else if (!requested.empty()) return false;
    else if (windows) {
        order.push_back({At1HalInstanceBackend_Vulkan, "Vulkan"});
        order.push_back({At1HalInstanceBackend_DX12, "Direct3D 12"});
    } else order.push_back({At1HalInstanceBackend_Primary, "the best API"});
    return true;
}

static bool prepare_surface(const SurfaceTarget &target);
static bool window_scene_extents_fit(std::uint32_t width, std::uint32_t height, int percent);

static bool surface_capabilities(At1HalAdapter adapter, At1HalSurfaceCapabilities &caps) {
    const auto status = at1HalSurfaceGetCapabilities(g_surface, adapter, &caps);
    if (status == At1HalStatus_Success && caps.formatCount && caps.presentModeCount &&
        (caps.usages & At1HalTextureUsage_RenderAttachment)) return true;
    std::fprintf(stderr, "[gpu] surface incompatible: capabilities status=%d formats=%zu presentModes=%zu usages=%llu\n",
                 int(status), caps.formatCount, caps.presentModeCount, static_cast<unsigned long long>(caps.usages));
    return false;
}

// A failed graphics API candidate releases all of its startup resources.
// Headless renderer tests can explicitly request a CPU WGPU device.
static bool open_backend(std::uint32_t backends, const char *name, const std::string &dxc_dll, const SurfaceTarget *target = nullptr) {
    const bool software_probe = !target && std::getenv("AT1_TEST_SOFTWARE_ADAPTER") != nullptr;
    auto id = AT1_HAL_CONTEXT_DESCRIPTOR_INIT;
    id.backends = backends;
    // Direct3D 12 turns the WGSL into HLSL and compiles that: with Microsoft's DXC (dxcompiler.dll + dxil.dll) or, without it, with the
    // old FXC that comes with Windows. A non-empty dxc_dll is the full path of dxcompiler.dll (dxil.dll sits beside it).
    if (!dxc_dll.empty()) {
        id.dx12ShaderCompiler = At1HalDx12Compiler_Dxc;
        id.dxcPath = At1HalStringView{dxc_dll.data(), dxc_dll.size()};
    } else {
        id.dx12ShaderCompiler = At1HalDx12Compiler_Fxc;
    }
    if (os::env("PS2_GPU_WGPU_LOG")=="1") {
        at1HalSetLogCallback(+[](At1HalLogLevel level,At1HalStringView message,void *) {
            if (!message.data) return;
            const auto length=message.length==AT1_HAL_STRLEN ? std::strlen(message.data) : message.length;
            std::fprintf(stderr,"[wgpu] level=%u %.*s\n",unsigned(level),
                int(std::min<std::size_t>(length,4096)),message.data);
        },nullptr);
        at1HalSetLogLevel(At1HalLogLevel_Warn);
    }
    g_instance = at1HalCreateContext(&id);
    if (!g_instance) {
        std::fprintf(stderr, "[gpu] %s: no instance\n", name);
        return false;
    }
    At1HalAdapter adapter = nullptr;
    const auto give_up = [&] {
        if (g_device) at1HalDeviceRelease(g_device);
        if (adapter) at1HalAdapterRelease(adapter);
        if (g_surface) at1HalSurfaceRelease(g_surface);
        at1HalContextRelease(g_instance);
        g_device = nullptr;
        g_adapter = nullptr;
        g_surface = nullptr;
        g_surface_target = {};
        g_instance = nullptr;
        return false;
    };
    // A compute-capable adapter may not support this actual HWND/layer. Select
    // against the instance-owned surface before creating any device or shaders.
    if (target && !prepare_surface(*target)) return give_up();
    At1HalAdapterOptions options = AT1_HAL_ADAPTER_OPTIONS_INIT;
    options.powerPreference = std::getenv("PS2_GPU_LOW_POWER") ? At1HalPowerPreference_LowPower : At1HalPowerPreference_HighPerformance;
    options.forceFallbackAdapter = software_probe;
    options.compatibleSurface = g_surface;
    adapter = at1HalSelectAdapter(g_instance, &options);
    if (!adapter) {
        std::fprintf(stderr, "[gpu] no adapter for %s\n", name);
        return give_up();
    }
    bool selected_dx12 = false;
    g_vendor_id = 0;
    At1HalAdapterInfo info = AT1_HAL_ADAPTER_INFO_INIT;
    if (at1HalAdapterGetInfo(adapter, &info) != At1HalStatus_Success) {
        std::fprintf(stderr, "[gpu] cannot verify selected adapter/backend for %s\n", name);
        return give_up();
    }
    {
        // Instance masks must not be mistaken for the actually selected API.
        if ((backends == At1HalInstanceBackend_Vulkan && info.backendType != At1HalBackendType_Vulkan) ||
            (backends == At1HalInstanceBackend_DX12 && info.backendType != At1HalBackendType_D3D12)) {
            std::fprintf(stderr, "[gpu] %s request selected a different API (%d): refusing backend substitution\n", name, static_cast<int>(info.backendType));
            at1HalAdapterInfoFreeMembers(info);
            return give_up();
        }
        selected_dx12 = info.backendType == At1HalBackendType_D3D12;
        g_vendor_id = info.vendorID;
        g_discrete_adapter = info.adapterType == At1HalAdapterType_DiscreteGPU;
        const char *api = info.backendType == At1HalBackendType_Vulkan ? "Vulkan" : info.backendType == At1HalBackendType_D3D12 ? "Direct3D 12" : info.backendType == At1HalBackendType_Metal ? "Metal" : "other";
        g_shader_backend = info.backendType == At1HalBackendType_Vulkan ? "vulkan" : selected_dx12 ? "dx12" : info.backendType == At1HalBackendType_Metal ? "metal" : "other";
        const bool software = info.adapterType == At1HalAdapterType_CPU;
        if (software && !software_probe)
            std::fprintf(stderr, "[gpu] %s CPU adapter refused (%.*s): native graphics requires a hardware adapter\n",
                name, static_cast<int>(info.device.length), info.device.data);
        else
            std::fprintf(stderr, "[gpu] %.*s (%.*s) on %s%s\n", static_cast<int>(info.device.length), info.device.data, static_cast<int>(info.description.length), info.description.data, api, software ? " (software adapter)" : "");
        at1HalAdapterInfoFreeMembers(info);
        if (software && !software_probe) return give_up();
    }
    if (g_surface) {
        At1HalSurfaceCapabilities caps = AT1_HAL_SURFACE_CAPABILITIES_INIT;
        const bool compatible = surface_capabilities(adapter, caps);
        at1HalSurfaceCapabilitiesFreeMembers(caps);
        if (!compatible) return give_up();
    }
    At1HalLimits supported = AT1_HAL_LIMITS_INIT;
    if (at1HalAdapterGetLimits(adapter, &supported) != At1HalStatus_Success) {
        std::fprintf(stderr, "[gpu] cannot query adapter limits\n");
        return give_up();
    }
    At1HalLimits limits = AT1_HAL_LIMITS_INIT;
    limits.maxStorageBufferBindingSize = supported.maxStorageBufferBindingSize;
    limits.maxBufferSize = supported.maxBufferSize;
    limits.maxTextureDimension2D = supported.maxTextureDimension2D;
    At1HalDeviceDescriptor dd = AT1_HAL_DEVICE_DESCRIPTOR_INIT;
    dd.requiredLimits = &limits;
    At1HalFeatureName features[3];
    g_timestamps = at1HalAdapterHasFeature(adapter, At1HalFeatureName_TimestampQuery) &&
        at1HalAdapterHasFeature(adapter, At1HalFeatureName_TimestampQueryInsideEncoders);
    if (g_timestamps) {
        features[dd.requiredFeatureCount++] = At1HalFeatureName_TimestampQuery;
        features[dd.requiredFeatureCount++] = At1HalFeatureName_TimestampQueryInsideEncoders;
    }
    if (at1HalAdapterHasFeature(adapter, At1HalFeatureName_DualSourceBlending)) features[dd.requiredFeatureCount++] = At1HalFeatureName_DualSourceBlending;  // exact native scene alpha when the adapter provides it
    dd.requiredFeatures = features;
    dd.uncapturedErrorCallbackInfo.callback = on_error;
    dd.deviceLostCallbackInfo = AT1_HAL_DEVICE_LOST_CALLBACK_INFO_INIT;
    dd.deviceLostCallbackInfo.callback = on_device_lost;
    g_device = at1HalOpenDevice(adapter, &dd);
    if (!g_device) {
        std::fprintf(stderr, "[gpu] no device on %s\n", name);
        return give_up();
    }
    if (at1HalDeviceGetLimits(g_device, &g_video_limits) != At1HalStatus_Success) {
        std::fprintf(stderr, "[gpu] cannot query granted device limits\n");
        return give_up();
    }
    g_adapter = adapter;
    // The requested backend mask may include DX12 even when wgpu selects Metal or Vulkan.
    g_dx12_compiler = selected_dx12 ? (dxc_dll.empty() ? "FXC" : "DXC") : nullptr;
    return true;
}

static bool select_backend([[maybe_unused]] bool windows, const SurfaceTarget *target = nullptr) {
    std::vector<BackendTry> order;
    const std::string requested_backend = os::env("PS2_GPU_BACKEND");
    const bool forced = !requested_backend.empty();
    if (!backend_order(requested_backend, windows, order)) {
        std::fprintf(stderr, "[gpu] invalid PS2_GPU_BACKEND=%s: expected vulkan, dx12 or d3d12; refusing implicit backend\n", requested_backend.c_str());
        return false;
    }
    const BackendTry *chosen = nullptr;
    for (const BackendTry &candidate : order) {
        const bool dx12 = (candidate.backends & At1HalInstanceBackend_DX12) != 0;
        // A compatible Vulkan adapter needs no Windows HLSL compiler.
        const auto dxc = dx12 ? find_dxc() : std::string{};
        const auto precompiled = dx12 ? qualified_dxc(dxc) : std::string{};
        bool opened = !precompiled.empty() && open_backend(candidate.backends,candidate.name,precompiled,target);
        if (opened) std::fprintf(stderr, "[gpu] DX12 startup uses the private precompiled DXIL helper\n");
        if (!opened && !dxc.empty())
            opened = open_backend(candidate.backends,candidate.name,dxc,target);
        if (!opened) {
            if (!dxc.empty()) std::fprintf(stderr, "[gpu] Direct3D 12 could not start with DXC: trying FXC\n");
            opened = open_backend(candidate.backends,candidate.name,{},target);
        }
        if (opened) {
            chosen = &candidate;
            break;
        }
    }
    if (!chosen) {
        if (forced) std::fprintf(stderr, "[gpu] requested PS2_GPU_BACKEND=%s is unavailable\n", order[0].name);
        return false;
    }
    if (forced) std::fprintf(stderr, "[gpu] graphics API: %s (asked for by PS2_GPU_BACKEND)\n", chosen->name);
    else if (chosen == &order[0] && order.size() > 1) std::fprintf(stderr, "[gpu] graphics API: %s (startup-first Windows default; PS2_GPU_BACKEND=dx12 restores the HLSL route)\n", chosen->name);
    else if (order.size() > 1) std::fprintf(stderr, "[gpu] graphics API: %s (%s could not be used, see above)\n", chosen->name, order[0].name);
    if (g_dx12_compiler) std::fprintf(stderr, "[gpu] Direct3D 12 shader compiler: %s (PS2_DX12_COMPILER=fxc|dxc picks)\n", g_dx12_compiler);
    if (std::strcmp(g_shader_backend, "vulkan") == 0)
        std::fprintf(stderr, "[gpu] shader route: WGSL -> SPIR-V -> Vulkan driver (no FXC/DXC); direct HAL pipeline creation\n");
    return true;
}

bool init(Mode m, const SurfaceTarget *target) {
    authored_scene::wide_geometry_owner.store(false,std::memory_order_release);
    if (m == Mode::off) return false;
    reset_native_images();
    g_native_display.reset();hw::scene_surface_bindings({});
    g_surface_readbacks={};
    struct Startup {
        bool completed = false;
        Startup() { g_initializing = true; }
        ~Startup() {
            g_initializing = false;
            if (!completed) {
                hw::authored_scene_device_reset();
                g_mode = g_current_mode = Mode::off;
            }
        }
    } startup;
    int render_percent = 100;
    if (const auto requested = os::env("PS2_RENDER_PERCENT"); !requested.empty() &&
        (!native_video::render_percent(requested.c_str(), render_percent) || !render_percent)) {
        std::fprintf(stderr, "[video] PS2_RENDER_PERCENT must be 50, 75, 100, 125, 150 or 200\n");
        return false;
    }
    g_render_percent = render_percent;

    const auto locale_root = os::env("PS2_AT1_TEXTURE_LOCALE_ROOT");
    std::future<void> locale_ready;
    const auto configure_hd = [&](at1::hd::Consumer::UserHdLoading loading) {
        try {
            g_hd.configure(os::env("PS2_NATIVE_TEXTURES"), locale_root,
                           os::env("PS2_AT1_TEXTURE_FIXES_ROOT"), loading);
        } catch (const std::exception &e) {
            std::fprintf(stderr, "[native-hd] config error: %s\n", e.what());
            throw;
        }
        // Only the preload touches the cache until it is joined. Backend
        // selection can run alongside these CPU-only, bounded file reads.
        if (target && !locale_root.empty()) {
            try { locale_ready = std::async(std::launch::async, [] { g_hd.prepare_localization(); }); }
            catch (const std::system_error &) { g_hd.prepare_localization(); }
        }
    };
    const bool early_locale = target && target->width && target->height && !locale_root.empty();
    if (early_locale) configure_hd(at1::hd::Consumer::UserHdLoading::background);
#ifdef _WIN32
    const bool windows = true;
#else
    const bool windows = false;
#endif
    if (!select_backend(windows, target)) {
        std::fprintf(stderr, "[video] native PC scene could not select a %s WGPU adapter\n",
            target ? "surface-compatible hardware" : "headless");
        return false;
    }
    if (target && (!target->width || !target->height)) {
        std::fprintf(stderr, "[video] windowed renderer requires a nonempty initial drawable\n");
        return false;
    }
    if (target && (target->width > g_video_limits.maxTextureDimension2D || target->height > g_video_limits.maxTextureDimension2D)) {
        std::fprintf(stderr, "[video] initial drawable %ux%u exceeds granted maxTextureDimension2D=%u; choose a smaller client size/desktop mode\n",
                     target->width, target->height, g_video_limits.maxTextureDimension2D);
        return false;
    }
    g_queue = at1HalDeviceGetQueue(g_device);
    g_live_submissions.bind_queue();

    // Packed raster replay/profiling had its own renderer. Native scenes use
    // the ordinary ordered submission in both windowed and offscreen runs.
    const bool window_scene = true;
    if (target && !window_scene_extents_fit(target->width, target->height, g_render_percent)) {
        std::fprintf(stderr, "[video] initial drawable %ux%u at %d%% exceeds native scene GPU limits "
                             "(storage %llu, buffer %llu, texture2D %u); choose a smaller render percentage or drawable\n",
                     target->width, target->height, g_render_percent,
                     static_cast<unsigned long long>(g_video_limits.maxStorageBufferBindingSize),
                     static_cast<unsigned long long>(g_video_limits.maxBufferSize), g_video_limits.maxTextureDimension2D);
        return false;
    }
    int requested_scale=1;
    if(const auto *scale=target ? nullptr : std::getenv("PS2_SCALE"))
        if(!native_video::decimal(scale,native_video::kMaxScale,requested_scale))
            throw std::runtime_error("invalid native sample density");
    g_scale=unsigned(requested_scale);
    if(const char *sharp=std::getenv("PS2_SHARP_2D"))g_sharp_2d=std::clamp(std::atoi(sharp),0,2);
    // Fixed-frame diagnostics retain synchronous replacement timing. The
    // windowed player can display original art while optional HD files arrive.
    const auto hd_loading = target ? at1::hd::Consumer::UserHdLoading::background :
                                                           at1::hd::Consumer::UserHdLoading::immediate;
    if (!early_locale) configure_hd(hd_loading);
    g_cache=make_buffer(std::uint64_t(kCacheWords)*4,At1HalBufferUsage_Storage|At1HalBufferUsage_CopyDst);
    g_cache_copy.assign(kCacheWords,0);
    if (g_timestamps) {
        At1HalQuerySetDescriptor qd = AT1_HAL_QUERY_SET_DESCRIPTOR_INIT;
        qd.type = At1HalQueryType_Timestamp;
        qd.count = 2;
        g_queries = at1HalDeviceCreateQuerySet(g_device, &qd);
        g_query_read = make_buffer(16, At1HalBufferUsage_MapRead | At1HalBufferUsage_CopyDst);
    }

    At1HalBindGroupLayoutEntry le[3]{AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT,AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT,AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT};
    constexpr unsigned binding[]{2,3,6};
    for(unsigned i=0;i<3;++i) {
        le[i].binding=binding[i];le[i].visibility=At1HalShaderStage_Compute;
        le[i].buffer.type=i ? At1HalBufferBindingType_ReadOnlyStorage : At1HalBufferBindingType_Uniform;
        le[i].buffer.hasDynamicOffset=i==0;le[i].buffer.minBindingSize=i==0 ? kParamStride : 0;
    }
    At1HalBindGroupLayoutDescriptor ld=AT1_HAL_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    ld.entryCount=3;ld.entries=le;g_layout=at1HalDeviceCreateBindGroupLayout(g_device,&ld);

    // Native text coverage has its own immutable-buffer composition program.
    At1HalShaderModuleDescriptor md = AT1_HAL_SHADER_MODULE_DESCRIPTOR_INIT;
    md.code = view(kNativeCanvasShader);
    const auto compile_start = std::chrono::steady_clock::now();
    // wgpu normally adds its own run-time checks to the shader: every buffer index clamped where the graphics API does not
    // bound it already, and a counter in every loop that breaks out after very many rounds. native_canvas.wgsl keeps its indices inside
    // its buffers itself (the explicit bounds there) and all its loops end, so PS2_GPU_TRUSTED=1 makes
    // the built-in draw program without them (the HAL adapter's at1HalCompileTrustedShader). On by default only for Intel graphics on Windows (trusted.hpp), where it was measured (a laptop).
#ifdef _WIN32
    const bool is_windows = true;
#else
    const bool is_windows = false;
#endif
    const char *trusted_why = "";
    const bool trusted = trusted_shader(g_vendor_id, is_windows, os::env("PS2_GPU_TRUSTED"), &trusted_why);
    if (trusted) std::fprintf(stderr, "[gpu] draw program without wgpu's run-time checks (%s)\n", trusted_why);
    // All compiler lanes join before this module can be released.
    const auto module = std::unique_ptr<std::remove_pointer_t<At1HalShaderModule>, decltype([](At1HalShaderModule value) {
        at1HalShaderModuleRelease(value);
    })>(
        trusted ? at1HalCompileTrustedShader(g_device, &md, At1HalShaderRuntimeChecks_None) : at1HalCompileShader(g_device, &md));
    if (!module) {
        std::fprintf(stderr, "[gpu] shader module creation failed on %s; refusing partial renderer\n", g_shader_backend);
        throw std::runtime_error("GPU shader module creation failed");
    }
    std::fprintf(stderr, "[shader-startup] backend=%s compiler=%s stage=module ms=%.0f\n", g_shader_backend, g_dx12_compiler ? g_dx12_compiler : "native",
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - compile_start).count());
    if(target) {
        At1HalBufferDescriptor resident=AT1_HAL_BUFFER_DESCRIPTOR_INIT;
        resident.size=std::min<std::uint64_t>(16u<<20,g_video_limits.maxBufferSize/16)&~std::uint64_t(3);
        resident.usage=At1HalBufferUsage_CopySrc|At1HalBufferUsage_CopyDst;
        if(resident.size>=1u<<20) {
            g_texture_resident.buffer=at1HalDeviceCreateBuffer(g_device,&resident);
            if(g_texture_resident.buffer)g_texture_resident.capacity=resident.size;
        }
    }
    // Explicit caption groups also work without an editable text table.
    // Compile the material lane when any such group can publish a canvas.
    battle::active = battle::requested(os::env("PS2_AT1_NATIVE_LABELS"),os::env("PS2_AT1_BATTLE_TEXT"),
        os::env("PS2_AT1_NATIVE_BATTLE_NAMES"),os::env("PS2_AT1_NATIVE_BATTLE_COMMANDS"),
        os::env("PS2_AT1_NATIVE_BATTLE_HEADINGS"),os::env("PS2_AT1_NATIVE_BATTLE_STATS"));
    const bool vulkan=std::strcmp(g_shader_backend,"vulkan")==0;
    ensure_capacity();

    if (window_scene) {
        // Press Start's retail M6 atlas has a distinct RGBA8 additive PSO
        // with the localization pack. Use its exact indexed source only to
        // plan startup; draw admission still verifies live texels and CLUT.
        const auto *title_locale=g_hd.override_source("6a18a63fd2d34991-4d389934a77c9229-00001e24");
        const bool localized_title=title_locale && title_locale->layer==at1::hd::OverrideLayer::localization;
        hw::Context hc{g_device, g_queue, g_layout, g_scale, kNativeCanvasShader, vulkan, localized_title, post::drain, g_discrete_adapter,
            [] { return motion::optional_finish.idle(); }};
        // The canvas uses the checked native canvas shader. A trusted
        // transfer module must never silently relax canvas runtime checks.
        hc.startup_canvas_module=trusted ? nullptr : module.get();
        g_pc_scene = hw::scene_init(hc);
        if (!g_pc_scene) throw std::runtime_error("native PC scene initialization failed");
        const auto authored_ready=hw::authored_scene_init(g_device,g_queue);
        if (!authored_ready)
            throw std::runtime_error("native scene material pipeline initialization failed");
        const auto aspect = ::at1::camera::drawable_aspect(target ? int(target->width) : 0, target ? int(target->height) : 0, g_options.widescreen);
        ::at1::camera::request_aspect(aspect);
        ::at1::camera::latch_aspect(); // no EE producer is running during cold init
        const auto rect=native_video::fit(target ? int(target->width) : 640,target ? int(target->height) : 448,aspect);
        const auto size = native_video::scene_extent(rect.width, rect.height, g_render_percent);
        native_scene_extent(size.width, size.height, native_video::kAt1RasterWidth, native_video::kAt1RasterHeight, g_options.widescreen, {}, false, aspect);
        std::fprintf(stderr, "[video] native PC scene: render %d%%, fitted %dx%d, raster target %ux%u\n",
                     g_render_percent, rect.width, rect.height, size.width, size.height);
    }
    if (locale_ready.valid()) locale_ready.get();
    {
        std::lock_guard lock(at1::hud_packets::mutex);
        at1::hud_packets::enabled.store(true,std::memory_order_release);
    }
    g_mode = m;
    g_current_mode = m;
    if (m == Mode::primary) {
        // Production geometry uses the ordinary source writer and scene_batch.
        // Never install the former private side painter as a second owner.
        authored_scene::wide_geometry_owner.store(g_pc_scene,std::memory_order_release);
    }
    startup.completed = true;
    return true;
}

bool dialogue_scope(at1::dialogue_scene::Edge edge,const at1::dialogue_scene::Ticket &ticket) {
    using at1::dialogue_scene::Edge;
    if (edge==Edge::cancel || g_mode!=Mode::primary || !g_device || !g_pc_scene) {
        hw::scene_dialogue_cancel();
        return false;
    }
    flush_all();
    if (edge==Edge::begin)return hw::scene_dialogue_begin(ticket);
    hw::SceneDialogueNativeCommands commands;
    if (ticket.actor_tip || ticket.portrait) {
        const auto end=g_commands.size();
        auto first=end;
        while (first && native_command(g_commands[first-1].pipeline)) --first;
        commands={static_cast<std::uint32_t>(first),static_cast<std::uint32_t>(end)};
    }
    return bool(hw::scene_dialogue_end(ticket,g_param_records,commands));
}

namespace {
bool draw_hud_caption(const State &,const at1::native_ui::Canvas &,const char **);
// A glyph allocation is immutable once published. Use its owner identity, not
// a repeated content scan. The existing GPU cache ring already pins entries
// through the command serial and queues dirty writes after the preceding job.
bool resident_ink_stream(const at1::native_ui::Canvas &canvas,std::vector<std::uint32_t> &words) {
    const auto resolve=[](const std::shared_ptr<const at1::native_ui::HighGlyph> &tile,unsigned &offset) {
        const auto key=std::uint64_t(reinterpret_cast<std::uintptr_t>(tile.get()))^0xC19A54FBD56239C1ull;
        const auto [first,last]=g_cache_index.equal_range(key);
        for(auto it=first;it!=last;++it) {
            auto &entry=*it->second;
            if(entry.ink_owner.lock()==tile) {
                entry.used=g_serial;offset=entry.offset;return true;
            }
        }
        if(!cache_insert(key,tile->data(),tile->size(),offset))return false;
        g_cache_entry->ink_owner=tile;
        return true;
    };
    if(at1::native_ui::make_ink_stream(canvas,resolve,words))return true;
    // Ring pressure can only retire older GPU reads at a submit boundary.
    // Re-resolve every glyph after that boundary; no stale atlas offset and
    // no dense/legacy draw on a miss.
    flush_all();submit(nullptr);
    return at1::native_ui::make_ink_stream(canvas,resolve,words);
}
}
bool draw_native_ui(const State &state, const at1::native_ui::Canvas &canvas, const char **reason) {
    if (reason) *reason = nullptr;
    const auto refuse = [&](const char *why) { if (reason) *reason = why; return false; };
    native_ui_bridge::Target target;
    // Validate before mutating the native submit arena.
    // Refusal changes no arena, batch, CLUT, target or presentation state.
    if (g_mode != Mode::primary) return refuse("non-primary-renderer");
    if (!g_device || !g_pc_scene) return refuse("native-ui-pipeline-unavailable");
    if (!native_ui_bridge::admit(state, canvas, target, reason)) return false;
    if(at1::hud_packets::active)return draw_hud_caption(state,canvas,reason);
    const auto writes=native_ui_bridge::write_rect(target,canvas);
    // Preserve acceptance (and the caller's original register retirement),
    // but an entirely clipped canvas cannot write either framebuffer bank.
    if (!writes) return true;
    std::vector<std::uint32_t> glyph_words;
    at1::native_ui::InkStream ink_stream;
    bool direct_high=false;
    if(canvas.ink) {
        if(!canvas.ink_opacity)return true;
    } else if(!canvas.ink_layers.empty()) {
        try {
            if(!at1::native_ui::make_ink_stream(canvas,ink_stream))return refuse("ink-stream-invalid");
        } catch(const std::bad_alloc &) {return refuse("native-ui-allocation");}
    } else if (canvas.glyph_mode) {
        if (!canvas.glyph_opacity || canvas.glyphs.empty()) return true;
        try {
            if (!at1::native_ui::make_glyph_stream(canvas, glyph_words)) return refuse("glyph-stream-invalid");
            direct_high=at1::native_ui::direct_high_coverage(canvas);
        }
        catch (const std::bad_alloc &) { return refuse("native-ui-allocation"); }
    } else {
        // Source-over with zero alpha changes no lane, including CT32 alpha
        // and CT24's physical high byte. Admission already checked opacity.
        if (std::none_of(canvas.rgba.begin(), canvas.rgba.end(),
                        [](auto pixel) { return pixel >> 24; })) return true;
    }
    const auto x = at1::native_ui::target_x(canvas);
    const auto width = at1::native_ui::target_width(canvas);
    flush_all(); // retire preceding uploads/batch BEFORE our independent canvas
    if(canvas.ink) {
        try {if(!resident_ink_stream(canvas,glyph_words))return refuse("resident-ink-atlas-capacity");}
        catch(const std::bad_alloc &){return refuse("resident-ink-allocation");}
    }
    hw::scene_position(static_cast<std::uint32_t>(g_commands.size()));
    const auto scene = hw::scene_canvas(target, canvas, static_cast<std::uint32_t>(g_param_records.size() * kParamStride));
    if (!scene.logical_w) return refuse("native-canvas-target-unavailable");

    const auto count=width*canvas.height;
    auto pixels=static_cast<std::uint32_t>(g_arena.size());
    {
        if(!canvas.ink_layers.empty()) {
            pixels=std::uint32_t(g_arena.size());
            auto *out=g_arena.grow(std::size_t(ink_stream.total_words)+1);
            std::copy(ink_stream.words.begin(),ink_stream.words.end(),out);
            for(const auto &part:ink_stream.payloads)
                std::copy(part.ink->samples.begin(),part.ink->samples.end(),out+part.offset);
            out[ink_stream.total_words]=0;
            for(const auto &part:ink_stream.payloads)
                g_texture_resident.admit_immutable(pixels+part.offset,part.ink,part.ink->samples,g_serial);
        } else {
            const auto &payload=canvas.ink || canvas.glyph_mode ? glyph_words : canvas.rgba;
            pixels=arena_append(payload.data(),payload.size()*4);
        }
    }
    const auto param = push_params({0, 0, std::uint32_t(x), std::uint32_t(canvas.y),
        width, canvas.height, pixels, target.left, target.right, target.top, target.bottom, target.psm,
        canvas.raster_scale, canvas.ink ? 9u : !canvas.ink_layers.empty() ? 8u : direct_high ? 6u : at1::native_ui::high_glyphs(canvas) ? 4u : canvas.glyph_mode ? 2u : 0u, count, canvas.width, std::uint32_t(canvas.x),
        scene.logical_w, scene.logical_h, scene.x, scene.y, scene.width, scene.height, hw::scene_x_projection(scene.x_scale),
        0,scene.source_x,scene.source_y,std::uint32_t(scene.logical_w!=0)});
    dispatch_linear(kNativeUi, count * g_scale * g_scale, param);
    return true;
}

bool draw_battle_numbers(const State &state, const at1::battle_numbers::Draw &draw, const char **reason) {
    if (reason) *reason=nullptr;
    const auto refuse=[&](const char *why){if(reason)*reason=why;return false;};
    if (!battle_numbers_bridge::valid(draw)) return refuse("invalid-number-owner");
    if (draw.frame!=frame_count()+1 || draw.epoch!=at1::hud_packets::epoch.load(std::memory_order_acquire))
        return refuse("number-frame-or-epoch");
    if (!battle_numbers_bridge::state(state,draw)) return refuse("number-material-state");
    if (at1::hud_packets::active) return refuse("number-transfer-active");
    const auto atlas=at1::battle_glyphs::find_atlas(*draw.owner);
    if (!atlas) return refuse("number-source-content");
    at1::native_ui::Canvas canvas;
    State effective=state;
    effective.ctx[0].alpha=0x44; // first digit run owns it; Burst was checked above
    native_ui_bridge::Target target;
    try {
        if (!compose_battle_numbers(draw,canvas)) return refuse("number-canvas");
        if (!native_ui_bridge::admit(effective,canvas,target,reason)) return false;
    } catch (const std::bad_alloc &) { return refuse("number-allocation"); }
    // Every fallible source check is complete. The ordinary native canvas
    // owner copies pixels to its submit arena before this call returns.
    const auto &ticket=draw.party;
    const at1::hud_packets::PartyCanvas part{ticket,draw.party_ordinal,draw.row.kind==at1::battle_numbers::Kind::stats};
    const bool party=ticket.invocation && ticket.frame==draw.frame && ticket.epoch==draw.epoch;
    const at1::hud_packets::PartyCanvasScope scoped_party(party?&part:nullptr);
    if (!draw_native_ui(effective,canvas,reason)) return false;
    if (trace_number(frame_count())) {
        const auto a=draw.row.current.number.text(),b=draw.row.maximum.number.text();
        std::fprintf(stderr,"[at1-battle-numbers] frame=%llu native=%.*s%c%.*s at=%d,%d glyphs=%u\n",
            static_cast<unsigned long long>(frame_count()),int(a.size()),a.data(),
            draw.row.kind==at1::battle_numbers::Kind::burst?'%':'/',int(b.size()),b.data(),
            canvas.x,canvas.y,draw.row.glyphs());
    }
    return true;
}

namespace {
bool make_window_ui_pipeline() {
    if(g_window_pipeline)return true;
    At1HalShaderModuleDescriptor md=AT1_HAL_SHADER_MODULE_DESCRIPTOR_INIT;
    md.code = view(kWindowUiShader);
    const auto module=at1HalCompileShader(g_device,&md);
    if(!module)return false;
    At1HalBindGroupLayoutEntry entries[3]={AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT,AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT,AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT};
    for(unsigned i=0;i<3;++i) {
        entries[i].binding=i;
        entries[i].visibility=i==2?At1HalShaderStage_Fragment:At1HalShaderStage_Vertex|At1HalShaderStage_Fragment;
        entries[i].buffer.type=i?At1HalBufferBindingType_ReadOnlyStorage:At1HalBufferBindingType_Uniform;
    }
    entries[0].buffer.minBindingSize=16;
    At1HalBindGroupLayoutDescriptor ld=AT1_HAL_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;ld.entryCount=3;ld.entries=entries;
    const auto layout=at1HalDeviceCreateBindGroupLayout(g_device,&ld);
    if(!layout){at1HalShaderModuleRelease(module);return false;}
    At1HalPipelineLayoutDescriptor pld=AT1_HAL_PIPELINE_LAYOUT_DESCRIPTOR_INIT;pld.bindGroupLayoutCount=1;pld.bindGroupLayouts=&layout;
    const auto pipeline_layout=at1HalDeviceCreatePipelineLayout(g_device,&pld);
    if(!pipeline_layout){at1HalBindGroupLayoutRelease(layout);at1HalShaderModuleRelease(module);return false;}
    At1HalBlendState blend=AT1_HAL_BLEND_STATE_INIT;
    blend.color.operation=blend.alpha.operation=At1HalBlendOperation_Add;
    blend.color.srcFactor=At1HalBlendFactor_SrcAlpha;blend.color.dstFactor=At1HalBlendFactor_OneMinusSrcAlpha;
    blend.alpha.srcFactor=At1HalBlendFactor_One;blend.alpha.dstFactor=At1HalBlendFactor_OneMinusSrcAlpha;
    At1HalColorTargetState color=AT1_HAL_COLOR_TARGET_STATE_INIT;color.format=g_surface_format;color.blend=&blend;
    At1HalFragmentState fragment=AT1_HAL_FRAGMENT_STATE_INIT;fragment.module=module;fragment.entryPoint=view("fs");fragment.targetCount=1;fragment.targets=&color;
    At1HalRenderPipelineDescriptor rd=AT1_HAL_RENDER_PIPELINE_DESCRIPTOR_INIT;
    rd.layout=pipeline_layout;rd.vertex.module=module;rd.vertex.entryPoint=view("vs");rd.fragment=&fragment;
    rd.primitive.topology=At1HalPrimitiveTopology_TriangleList;rd.primitive.cullMode=At1HalCullMode_None;
    g_window_pipeline=at1HalDeviceCreateRenderPipeline(g_device,&rd);
    at1HalPipelineLayoutRelease(pipeline_layout);at1HalShaderModuleRelease(module);
    if(!g_window_pipeline){at1HalBindGroupLayoutRelease(layout);return false;}
    g_window_layout=layout;return true;
}
WindowReceipts encode_window_ui(At1HalRenderPass pass,const WindowPicture &window,
                                at1::window_ui::FittedViewport fitted,bool canonical) {
    WindowReceipts receipts{};
    if((!window.visible_hud() && (!canonical || !window.layers[1])) ||
       !g_window_pipeline || !window_fits_drawable(window.display) ||
       (canonical && !at1::window_ui::same_display(window.display,at1::window_ui::display())))return receipts;
    std::optional<bool> previous_hud;
    At1HalBindGroup previous_group{};
    const auto draw=[&](const WindowLayer &layer,unsigned draws) {
        if (!draws || !layer.gpu || !layer.gpu->group) return false;
        const bool hud=layer.packet.layer==at1::window_ui::Layer::hud;
        const auto instances=hud ? at1::window_ui::hud_fitted_instances(window.display,fitted)
                                 : std::optional<std::uint32_t>{0};
        if(!instances)return false;
        if(!previous_hud) {
            at1HalRenderPassSetViewport(pass,0,0,float(g_surface_width),float(g_surface_height),0,1);
            at1HalRenderPassSetPipeline(pass,g_window_pipeline);
        }
        if(previous_hud!=hud) {
            if(hud)at1HalRenderPassSetScissorRect(pass,unsigned(fitted.x),unsigned(fitted.y),
                                                       unsigned(fitted.width),unsigned(fitted.height));
            else at1HalRenderPassSetScissorRect(pass,0,0,g_surface_width,g_surface_height);
            previous_hud=hud;
        }
        if(previous_group!=layer.gpu->group)
            at1HalRenderPassSetBindGroup(pass,0,previous_group=layer.gpu->group,0,nullptr);
        at1HalRenderPassDraw(pass,6,draws,0,*instances);
        return true;
    };
    // Borrow only the authored base. Its previous overlays are outside the
    // draw prefix, and the base cannot produce a canonical UI receipt.
    if (const auto &base=window.encounter_base; base && !g_overlay.on)
        draw(*base,base->packet.encounter_base_draws);
    const auto count=canonical ? window.layers.size() : 1u;
    for(unsigned i=0;i<count;++i) {
        const auto &layer=window.layers[i];
        if (!layer || !draw(*layer,unsigned(layer->packet.draws.size()))) continue;
        if(canonical)receipts[i]={layer->packet.frame,layer->packet.space.display.revision,layer->packet.owner_epoch,layer->packet.layer};
    }
    return receipts;
}
}

bool draw_window_ui(const at1::window_ui::Canvas &canvas,const char **reason) {
    if(reason)*reason=nullptr;
    const auto refuse=[&](const char *why){if(reason)*reason=why;return false;};
    if(g_mode!=Mode::primary || !g_device || !g_surface || g_device_lost.load(std::memory_order_acquire))return refuse("window-renderer-unavailable");
    if(!g_window_pipeline)return refuse("window-pipeline-unavailable");
    if(!at1::window_ui::valid(canvas))return refuse("invalid-window-canvas");
    if(!g_window_pictures.can_stage(canvas.layer,canvas.frame))return refuse("window-source-retired");
    const auto current=at1::window_ui::display();
    if(!at1::window_ui::same_display(canvas.space.display,current) ||
       current.drawable_width!=int(g_surface_width) || current.drawable_height!=int(g_surface_height))return refuse("stale-window-geometry");
    try {
        at1::window_ui::Packet packet;
        if(!at1::window_ui::encode(canvas,packet))return refuse("window-payload-invalid");
        const auto draw_bytes=packet.draws.size()*sizeof(at1::window_ui::Draw);
        const auto atlas_bytes=packet.atlas.size()*sizeof(std::uint32_t);
        const auto limit=std::min(g_video_limits.maxBufferSize,g_video_limits.maxStorageBufferBindingSize)&~std::uint64_t(3);
        if(draw_bytes>limit || atlas_bytes>limit)return refuse("window-payload-device-limit");
        const auto shown=g_window_pictures.shown(current)[packet.layer==at1::window_ui::Layer::hud?0:1];
        if(shown && shown->packet.space==packet.space && shown->packet.draws==packet.draws && shown->packet.atlas==packet.atlas) {
            auto layer=std::make_shared<WindowLayer>();
            layer->packet=std::move(packet);layer->gpu=shown->gpu;
            return g_window_pictures.stage(std::move(layer)) || refuse("window-source-retired");
        }
        if(auto *pending=g_window_pictures.pending_hud(packet);
           pending && pending->gpu.use_count()==1 && draw_bytes<=pending->gpu->draw_capacity && atlas_bytes<=pending->gpu->atlas_capacity) {
            // The previous payload is a byte/field-identical prefix of this
            // same unpresented frame. Its unused suffix has no GPU readers.
            const auto draws=pending->packet.draws.size(),pixels=pending->packet.atlas.size();
            const auto draw_offset=draws*sizeof(at1::window_ui::Draw);
            const auto atlas_offset=pixels*sizeof(std::uint32_t);
            at1HalQueueWriteBuffer(g_queue,pending->gpu->draws,draw_offset,packet.draws.data()+draws,draw_bytes-draw_offset);
            if(atlas_bytes>atlas_offset)
                packet.atlas.visit(pixels,[&](std::size_t offset,std::span<const std::uint32_t> block){
                    at1HalQueueWriteBuffer(g_queue,pending->gpu->atlas,offset*sizeof(std::uint32_t),block.data(),block.size_bytes());
                });
            pending->packet=std::move(packet);return true;
        }
        auto layer=std::make_shared<WindowLayer>();layer->packet=std::move(packet);
        auto payload=std::make_shared<WindowLayer::Payload>();
        auto &gpu=*payload;
        const auto capacity=[&](std::size_t bytes,std::size_t floor) {
            if(canvas.layer!=at1::window_ui::Layer::hud)return bytes;
            // Window UI validity bounds both requested sizes well below
            // size_t max. Round up for amortized growth, but never past WGPU.
            return std::size_t(std::min<std::uint64_t>(std::bit_ceil(std::max(bytes,floor)),limit));
        };
        gpu.draw_capacity=capacity(draw_bytes,256);gpu.atlas_capacity=capacity(atlas_bytes,1024);
        const auto buffer=[&](std::size_t bytes,At1HalBufferUsage usage) {
            At1HalBufferDescriptor desc=AT1_HAL_BUFFER_DESCRIPTOR_INIT;desc.size=bytes;desc.usage=usage|At1HalBufferUsage_CopyDst;
            return at1HalDeviceCreateBuffer(g_device,&desc);
        };
        gpu.surface=buffer(16,At1HalBufferUsage_Uniform);
        gpu.draws=buffer(gpu.draw_capacity,At1HalBufferUsage_Storage);
        gpu.atlas=buffer(gpu.atlas_capacity,At1HalBufferUsage_Storage);
        if(!gpu.surface || !gpu.draws || !gpu.atlas)return refuse("window-buffer-allocation");
        At1HalBindGroupEntry entries[3]={AT1_HAL_BIND_GROUP_ENTRY_INIT,AT1_HAL_BIND_GROUP_ENTRY_INIT,AT1_HAL_BIND_GROUP_ENTRY_INIT};
        const At1HalBuffer buffers[]{gpu.surface,gpu.draws,gpu.atlas};
        for(unsigned i=0;i<3;++i){entries[i].binding=i;entries[i].buffer=buffers[i];entries[i].size=AT1_HAL_WHOLE_SIZE;}
        At1HalBindGroupDescriptor desc=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;desc.layout=g_window_layout;desc.entryCount=3;desc.entries=entries;
        gpu.group=at1HalDeviceCreateBindGroup(g_device,&desc);
        if(!gpu.group)return refuse("window-group-allocation");
        const float surface[]{float(current.drawable_width),float(current.drawable_height),float(canvas.space.width),float(canvas.space.height)};
        at1HalQueueWriteBuffer(g_queue,gpu.surface,0,surface,sizeof surface);
        at1HalQueueWriteBuffer(g_queue,gpu.draws,0,layer->packet.draws.data(),draw_bytes);
        layer->packet.atlas.visit(0,[&](std::size_t offset,std::span<const std::uint32_t> block){
            at1HalQueueWriteBuffer(g_queue,gpu.atlas,offset*sizeof(std::uint32_t),block.data(),block.size_bytes());
        });
        // A late/dropped source cannot overwrite a retained page. Once sealed
        // a layer is immutable; an encoded async job owns its references.
        layer->gpu=std::move(payload);
        if(!g_window_pictures.stage(std::move(layer)))return refuse("window-source-retired");
        return true;
    } catch(const std::bad_alloc &) {return refuse("window-payload-allocation");}
}

#include "at1_hud_gpu.inc"

// Material provenance is a property of the real primitive and its
// effective setup, not whether the canonical tile raster has any samples.
// Call after prior conflicting uploads/draws have been ordered in either route.
static void mark_scene_static_material(const std::uint32_t *setup,std::uint32_t *rec,
                                       int count,bool owned=false) {
    if (!g_pc_scene || !owned) return;
    const auto flags=setup[0];
    if ((rec[1]&255u)==0 && (flags&(2u|8u|64u|512u|16384u))==(2u|512u|16384u) &&
        ((setup[7]>>8)&2u) && (setup[14]<=2 || setup[14]==0x0au))rec[1]|=hw::kSceneStaticTexture;
    std::array<std::uint32_t,2> bounds{};
    if(count>=2 && (native_sprite_sampling::unit_texel_centers(setup,rec,bounds) ||
        native_sprite_sampling::doubled_point_texel_centers(setup,rec,bounds)))rec[1]|=hw::kSceneStaticSprite;
}

static unsigned scene_battle_caption(const at1::hd::Request &request,
                                     const std::uint32_t *setup,const Vertex *v,int count,
                                     unsigned primitive) {
    return primitive==6 && (setup[0]&(2u|16u))==(2u|16u) && count>=2
        ? battle::caption(request.tex0,v[0].u,v[0].v,v[1].u,v[1].v) : battle::no_caption;
}

// Preserve real source geometry before the fixed GS scissor discards it.
// It shares the material resolver and immutable command ordering, retaining
// source-owned images and explicit surface identities throughout the draw.
static bool draw_native_unclipped(const State &st, std::uint64_t attr, const SetupCache &cache,
                           std::uint32_t (&record)[kPrimWords],const hse::RasterKey *hse_key,
                           const std::uint32_t *s,const Vertex *vertices,int vertex_count,
                           const SpriteImageMaterial &source_image) {
    if (!g_pc_scene) return false;
    const char *refusal = nullptr;
    if (!hw::scene_unclipped_visible(s,record,0,&refusal)) {
        const auto frame = frame_count();
        if (scene_audit_includes(frame))
            hw::scene_audit_wide_refusal(hw::WideRefusal::visibility,refusal,frame,
                static_cast<std::uint32_t>(g_commands.size()),{s[1],s[2],s[3],s[5],s[6]});
        return false;
    }
    hse::raster_decline(hse_key,hse::RasterStage::hw_only);
    auto &b=g_batch;
    const auto count=static_cast<unsigned>(b.prims.size()/kPrimWords);
    if (wave_probe()!=WaveProbe::reference && wave_strip_shape(record) &&
        count && b.scene_only.size()+count<kWaveBatchLimit && !cache.mip[0] &&
        (!b.scene_only.empty() || wave_batch(b,count,~0u))) {
        const auto si=b.prims[0];
        const auto *base=b.setups.data()+si*kSetupWords;
        const bool same_image=si<b.images.size() ? b.images[si]==source_image : source_image==SpriteImageMaterial{};
        if (same_image && same_strip_material(s,base) && record[24]<=s[23] &&
            wave_strip_fits(record,wave_strip_axis(record),1u<<(s[15]&255u),1u<<(s[15]>>8))) {
            auto &entry=b.scene_only.emplace_back();
            entry.before=count;
            std::copy_n(record,kPrimWords,entry.shape.begin());
            entry.shape[0]=si;
            entry.shape[2]=0;
            entry.shape[3]=((native_video::kAt1RasterHeight-1u)<<16)|(b.fbw*64u-1u);

            ++g_wave_native_only_joined;
            return true;
        }
    }
    emit_all();

    b.fbp=s[1]; b.fbw=s[2]; b.fpsm=s[3]; b.zbp=s[5]; b.zpsm=s[6];
    const auto &target=st.ctx[(attr>>9)&1u];
    b.color_resource=target.native_color;b.depth_resource=target.native_depth;
    b.zte=(s[0]&512u)!=0; b.zwrite=b.zte && !(s[0]&32u);
    // Material hazards conservatively cover the source target. These bounds
    // are planner metadata only; native vertex/scissor selection uses raw XY.
    b.minx=b.miny=0; b.maxx=int(b.fbw*64u)-1; b.maxy=native_video::kAt1RasterHeight-1;
    b.setups.assign(s,s+kSetupWords);
    b.images.assign(1,source_image);
    b.mips.assign(cache.mip,cache.mip+kMipWords); b.any_mip=cache.mip[0]!=0;
    if (hd_material_tracking()) {
        const auto request=hd_request(st,attr);
        b.hd.push_back(request);
        if (battle::active)
            b.battle_caption.push_back(scene_battle_caption(request,s,vertices,vertex_count,unsigned(st.prim&7u)));
    }
    mark_scene_static_material(s,record,vertex_count,bool(source_image.texture));
    record[0]=0; record[2]=0; record[3]=std::uint32_t(b.maxx)|(std::uint32_t(b.maxy)<<16);
    b.prims.append(record,kPrimWords);

    const auto material=plan_hd(1);
    auto batch=scene_input(b,b.prims.data(),1);
    batch.wide_only=true;
    record_scene_input(b,batch,material);
    reset_batch(); // discard the temporary shape; canonical queue is unchanged
    return true;
}

static std::optional<FringeProof> fringe_native_proof(const State &state,const q38_source::Receipt &source) {
    if (!g_pc_scene || !q38_source::current(source) || !source.image_source || !source.palette_source ||
        (source.tex0>>51)!=(1u<<10)) return {};
    const auto &c=state.ctx[0];
    const auto tw=unsigned(source.tex0>>26)&15u,th=unsigned(source.tex0>>30)&15u;
    const auto &a=source.lower[0],&b=source.lower[1];
    if (tw>10 || th>10 || a.x>=b.x || a.y>=b.y || b.x>65535 || b.y>65535 ||
        a.z>0xffffff || b.z>0xffffff || std::max({a.u,a.v,b.u,b.v})>0x3fff ||
        std::ranges::any_of(source.pack_rgba,[](unsigned value){return value>255;}) ||
        (c.clamp&15u)!=5u || ((c.tex1>>2)&7u) || ((c.tex1>>5)&15u)!=3u) return {};
    State lower=state;lower.ctx[0].tex0=source.tex0;
    std::array<std::uint32_t,kSetupWords> setup{};
    make_setup(lower,state.prim,setup.data());
    auto image=bind_native_image(setup.data(),nullptr,source.image_source,source.palette_source);
    if (!image || !image->palette || image->palette_format!=PSMCT32 || image->images[0]->format!=PSMT4HL) return {};
    const auto taps=[](unsigned first,unsigned last,unsigned size) {
        return std::pair{unsigned(std::clamp(int(std::min(first,last)/16)-1,0,int(size)-1)),
                         unsigned(std::clamp(int(std::max(first,last)/16)+1,0,int(size)-1))};
    };
    const auto [x0,x1]=taps(a.u,b.u,1u<<tw);const auto [y0,y1]=taps(a.v,b.v,1u<<th);
    unsigned alpha_max=0;
    const auto &pixels=*image->images[0];
    for (unsigned y=y0;y<=y1;++y) for (unsigned x=x0;x<=x1;++x) {
        const auto index=image->palette_first+(pixels.samples[std::size_t(y)*pixels.width+x]&15u);
        alpha_max=std::max(alpha_max,image->palette->entries[index]>>24);
    }
    if (alpha_max>128) return {};
    hw::FringeMaterial material{};
    material.owner=source.epoch;material.revision=image->images[0]->revision;
    material.tex0=source.tex0;material.tex1=c.tex1;material.alpha_max=alpha_max;material.ready=true;
    material.image=std::move(image);material.color_resource=c.native_color;material.depth_resource=c.native_depth;
    hw::SceneBatch target{};
    target.setups=setup.data();target.setup_count=1;
    target.fbp=setup[1];target.fbw=setup[2];target.fpsm=setup[3];target.zbp=setup[5];target.zpsm=setup[6];
    target.maxx=int(c.native_width)-1;target.maxy=int(c.native_height)-1;
    target.color_resource=c.native_color;target.depth_resource=c.native_depth;
    hw::scene_display_target(target);
    const auto position=hw::scene_fringe_position(material,fringe_prefix_setup(g_batch));
    if (!position.lifetime) return {};
    return FringeProof{source.epoch,source.invocation,g_serial,g_commands.size(),g_batch.prims.size()/kPrimWords,position};
}

static void append_fringe_neighbour(Batch &b, const std::uint32_t (&shape)[kPrimWords],
                                    const q38_source::Receipt *source, std::optional<FringeProof> proof,
                                    const State &st) {
    const auto &c = st.ctx[0]; // q38_source::neighbour proved PRMODECONT/context 0
    if (!source || !proof || proof->epoch != source->epoch || proof->invocation != source->invocation ||
        proof->commands != g_commands.size() || !fringe_proof_current(*proof,b,b.prims.size()/kPrimWords) ||
        (c.clamp & 15u) != 5u || ((c.tex1 >> 2) & 7u) || ((c.tex1 >> 5) & 15u) != 3u) {
        append_batch_shape(b,shape,nullptr,source);
        return;
    }
    auto &position = proof->position;
    position.material.tex1 = c.tex1;
    hw::FringeCandidate lower{position,position.material,{},{}};
    State state = st; // no TEX0/CLD write; these are native-only records
    state.ctx[0].tex0 = source->tex0;
    make_setup(state,st.prim,lower.setup.data());
    auto &r = lower.primitive;
    const auto &a = source->lower[0], &z = source->lower[1];
    const auto &rgba = source->pack_rgba;
    const int ofx = c.xyoffset & 65535u, ofy = (c.xyoffset >> 32) & 65535u;
    r[1] = 1;
    r[4] = f2u((int(a.x)-ofx)/16.0f); r[5] = f2u((int(a.y)-ofy)/16.0f);
    r[6] = f2u((int(z.x)-int(a.x))/16.0f); r[7] = f2u((int(z.y)-int(a.y))/16.0f);
    r[11] = 255u<<8; // original flat writer's fog byte, proved by Q38 source admission
    r[13] = rgba[0] | rgba[1]<<8 | rgba[2]<<16 | rgba[3]<<24;
    r[15] = f2u(float(a.u)); r[16] = f2u(float(a.v));
    r[18] = f2u(float(z.u)); r[19] = f2u(float(z.v)); r[20] = f2u(1.f); r[24] = z.z;
    append_batch_shape(b,shape,&lower,source);
    b.fringe_proof = std::move(proof);
}

static std::optional<hw::ScenePartySprite> scene_party_sprite(const Vertex *v,unsigned primitive) {
    namespace packets = at1::hud_packets;
    const auto xyz=[](const Vertex &a) {return std::uint64_t(a.x)|(std::uint64_t(a.y)<<16)|(std::uint64_t(a.z)<<32);};
    const auto *p=packets::active_scene_party;
    // Queued DMA can run after EE has advanced. Exact picture admission
    // compares this immutable source token, not the live EE counter.
    if (!p || !packets::current(*p) ||
        xyz(v[0])!=p->first.actual || xyz(v[1])!=p->second.actual) return {};
    const auto &source=p->first;
    return hw::ScenePartySprite{primitive,{{source.scene_invocation,source.frame,source.epoch,source.display},
        source.reserved,packets::scene_party_card(source.family)}};
}

static bool draw_impl(const State &st, const Vertex *v, int count) {
    const auto *q38_neighbour=q38_source::neighbour(st,v,count);
    auto fringe_proof = q38_neighbour ? fringe_native_proof(st,*q38_neighbour) : std::nullopt;
    const auto *const hse_key=hse::raster_scope?hse::take_raster(&st,v,count):nullptr;
    if (draw_original_hud(st,v,count))return true;
    std::uint64_t attr = st.prim;
    if (!(st.prmodecont & 1u)) attr = (st.prim & 7u) | (st.prmode & ~7ull);
    const std::uint32_t prim = static_cast<std::uint32_t>(st.prim) & 7u;
    const Context &c = st.ctx[(attr >> 9) & 1u];
    SetupCache &cache = g_setup_cache;
    if (cache.generation != g_setup_generation || cache.attr != attr || cache.color_resource!=c.native_color || cache.depth_resource!=c.native_depth
        ) {
        cache.generation = g_setup_generation;
        cache.attr = attr;
        cache.color_resource=c.native_color;cache.depth_resource=c.native_depth;
        cache.serial = ++g_setup_serials;
        const std::uint32_t *w = cache.setup;
        cache.flags = make_setup(st, attr, cache.setup);
        cache.key = static_cast<std::uint64_t>(w[1]) | (static_cast<std::uint64_t>(w[2]) << 14) | (static_cast<std::uint64_t>(w[3]) << 20) |
                    (static_cast<std::uint64_t>(w[5]) << 26) | (static_cast<std::uint64_t>(w[6]) << 40);
        cache.mip_top = make_mip(st, attr, cache.mip);
    }
    const std::uint32_t *setup = cache.setup;
    const std::uint32_t flags = cache.flags;
    const auto source_image=scene_sprite_image(st,v,count,setup,cache.mip);
    const bool fst = flags & 16u, iip = flags & 1u;
    const int ofx = static_cast<int>(c.xyoffset & 0xFFFFu), ofy = static_cast<int>((c.xyoffset >> 32) & 0xFFFFu);
    const int scax0 = static_cast<int>(setup[10] & 0xFFFFu), scax1 = static_cast<int>(setup[10] >> 16);
    const int scay0 = static_cast<int>(setup[11] & 0xFFFFu), scay1 = static_cast<int>(setup[11] >> 16);
    const auto sx = [&](const Vertex &p) { return (static_cast<float>(p.x) - static_cast<float>(ofx)) / 16.0f; };
    const auto sy = [&](const Vertex &p) { return (static_cast<float>(p.y) - static_cast<float>(ofy)) / 16.0f; };
    const float samples = static_cast<float>(g_scale);

    std::uint32_t rec[kPrimWords]{};
    int minx, miny, maxx, maxy;
    switch (prim) {
    case 3: case 4: case 5: {
        if (count < 3) return false;
        // the corners, the edge rule and the box as vectors (setup.hpp; tests/draw_setup.cpp checks it against the scalar arithmetic)
        int box[4];
        if (!prim_setup::triangle(rec, box, v, ofx, ofy, samples, setup[10], setup[11], fst, iip)) {
            hse::raster_decline(hse_key,hse::RasterStage::culled);
            return false;
        }
        minx = box[0];
        miny = box[1];
        maxx = box[2];
        maxy = box[3];
        break;
    }
    case 6: {
        const float x0 = sx(v[0]), y0 = sy(v[0]), x1 = sx(v[1]), y1 = sy(v[1]);
        minx = std::max(scax0, static_cast<int>(std::ceil(std::min(x0, x1))));
        maxx = std::min(scax1, static_cast<int>(std::ceil(std::max(x0, x1))) - 1);
        miny = std::max(scay0, static_cast<int>(std::ceil(std::min(y0, y1))));
        maxy = std::min(scay1, static_cast<int>(std::ceil(std::max(y0, y1))) - 1);
        rec[1] = 1;
        rec[4] = f2u(x0);
        rec[5] = f2u(y0);
        rec[6] = f2u(x1 - x0);
        rec[7] = f2u(y1 - y0);
        attrs(rec, 0, v[0], fst, nullptr);
        attrs(rec, 1, v[1], fst, nullptr);
        rec[24] = v[1].z;
        break;
    }
    case 1: case 2: {
        const float x0 = sx(v[0]), y0 = sy(v[0]), x1 = sx(v[1]), y1 = sy(v[1]);
        const int steps = static_cast<int>(std::max(std::fabs(x1 - x0), std::fabs(y1 - y0)));
        minx = std::max(scax0, static_cast<int>(std::floor(std::min(x0, x1))) - 1);
        maxx = std::min(scax1, static_cast<int>(std::ceil(std::max(x0, x1))) + 1);
        miny = std::max(scay0, static_cast<int>(std::floor(std::min(y0, y1))) - 1);
        maxy = std::min(scay1, static_cast<int>(std::ceil(std::max(y0, y1))) + 1);
        rec[1] = 2;
        rec[4] = f2u(x0);
        rec[5] = f2u(y0);
        rec[6] = f2u(x1);
        rec[7] = f2u(y1);
        rec[8] = static_cast<std::uint32_t>(steps);
        attrs(rec, 0, v[0], fst, iip ? nullptr : &v[1]);
        attrs(rec, 1, v[1], fst, nullptr);
        rec[24] = v[0].z;
        rec[25] = f2u(static_cast<float>(static_cast<std::int64_t>(v[1].z) - static_cast<std::int64_t>(v[0].z)));
        break;
    }
    case 0: {
        const int x = static_cast<int>(sx(v[0])), y = static_cast<int>(sy(v[0]));
        minx = maxx = x;
        miny = maxy = y;
        if (x < scax0 || x > scax1 || y < scay0 || y > scay1) return false;
        rec[1] = 3;
        rec[4] = static_cast<std::uint32_t>(x);
        rec[5] = static_cast<std::uint32_t>(y);
        attrs(rec, 0, v[0], fst, nullptr);
        rec[24] = v[0].z;
        break;
    }
    default:
        return false;
    }

    minx = std::max(minx, 0);
    miny = std::max(miny, 0);
    maxx = std::min(maxx, 2047);
    maxy = std::min(maxy, 2047);
    if (minx > maxx || miny > maxy) {
        const bool admitted=draw_native_unclipped(st,attr,cache,rec,hse_key,setup,v,count,source_image);
        hse::raster_decline(hse_key,hse::RasterStage::culled);
        return admitted;
    }

    if (g_batch_log_frame > 1 && frame_count() == g_batch_log_frame) {  // PS2_BATCH_LOG=<frame>: every shape of that frame, for working out how the batches could be cut differently offline
        int r[4] = {0, 0, 0, 0};
        const bool ok = (flags & 2u) && texel_rect(setup, v, count, prim, fst, r);
        std::fprintf(stderr, "[shape] box %d %d %d %d tex %d ok %d rect %d %d %d %d tbp %u tpsm %u fbp %u fpsm %u zbp %u zte %d zmsk %d key %llu\n", minx, miny, maxx, maxy, (flags & 2u) ? 1 : 0, ok, r[0], r[1], r[2], r[3], setup[12], setup[14],
                     setup[1], setup[3], setup[5], (flags & 512u) ? 1 : 0, (flags & 32u) ? 1 : 0, static_cast<unsigned long long>(cache.key));
    }

    Batch &b = g_batch;
    const bool zte = flags & 512u;
    const std::uint64_t key = cache.key;
    if (!b.scene_only.empty() && (!wave_strip_shape(rec) || !same_strip_material(setup,b.setups.data()+b.prims[0]*kSetupWords) ||
        cache.mip[0] || q38_neighbour || at1::hud_packets::active_portrait || b.prims.size()/kPrimWords+b.scene_only.size()>=kWaveBatchLimit)) emit_all();
    if (b.key != ~0ull && (b.key != key || b.color_resource!=c.native_color || b.depth_resource!=c.native_depth)) {
        g_why = kWhyKey;
        emit_all();
    }

    if (b.prims.empty()) {
        b.color_resource=c.native_color;b.depth_resource=c.native_depth;

        b.key = key;
        b.fbp = setup[1];
        b.fbw = setup[2];
        b.fpsm = setup[3];
        b.zbp = setup[5];
        b.zpsm = setup[6];
        b.zte = false;
        b.zwrite = false;

    }
    b.zte = b.zte || zte;
    b.zwrite = b.zwrite || (zte && !(flags & 32u));
    const std::size_t setups = b.setups.size() / kSetupWords;
    const bool track_texture = hd_material_tracking();
    const auto request = track_texture ? hd_request(st, attr) : at1::hd::Request{};
    // A selected, exact locale DDS can also consume the native command
    // material when the optional loose retail source catalog is unavailable.
    const bool track_battle = battle::active && track_texture;
    // A newly served battle resource can arm this observer while a prior
    // unrelated draw is still queued. Existing setups have no typed material.
    if (track_battle && b.battle_caption.empty()) b.battle_caption.resize(setups,battle::no_caption);
    if (track_texture && b.hd.empty()) b.hd.resize(setups);
    if(b.images.size()<setups)b.images.resize(setups);
    const auto caption = track_battle ? scene_battle_caption(request,setup,v,count,prim) : battle::no_caption;
    const bool same_caption = !track_battle || (!b.battle_caption.empty() && b.battle_caption.back()==caption);
    const bool same_image=!setups || b.images.back()==source_image;
    std::uint32_t setup_index;
    if (setups && b.setup_serial == cache.serial && same_caption && same_image) {
        // the setup words did not change since the shape that wrote the last entry (the cache is only rebuilt in the block at the top)
        setup_index = static_cast<std::uint32_t>(setups - 1);
    } else {
        if (setups && std::memcmp(b.setups.data() + (setups - 1) * kSetupWords, setup, kSetupWords * 4) == 0 &&
            std::memcmp(b.mips.data() + (setups - 1) * kMipWords, cache.mip, kMipWords * 4) == 0 &&
            same_caption && same_image && (!track_texture || (!b.hd.empty() && hd_same(b.hd.back(), request)))) {
            setup_index = static_cast<std::uint32_t>(setups - 1);
        } else {
            setup_index = static_cast<std::uint32_t>(setups);
            b.setups.insert(b.setups.end(), setup, setup + kSetupWords);
            b.images.push_back(source_image);
            if (track_texture) b.hd.push_back(request);
            if (track_battle) b.battle_caption.push_back(caption);
            b.mips.insert(b.mips.end(), cache.mip, cache.mip + kMipWords);
            if (cache.mip[0]) {
                b.any_mip = true;
                ++(cache.mip_top ? g_mip_setups : g_filter_setups);
            }
        }
        b.setup_serial = cache.serial;
    }
    if (cache.mip[0]) ++(cache.mip_top ? g_mip_shapes : g_filter_shapes);
    mark_scene_static_material(setup,rec,count,bool(source_image.texture));
    rec[0] = setup_index;
    rec[2] = static_cast<std::uint32_t>(minx) | (static_cast<std::uint32_t>(miny) << 16);
    rec[3] = static_cast<std::uint32_t>(maxx) | (static_cast<std::uint32_t>(maxy) << 16);
    if (g_pc_scene && prim==6 && count==2) {
        if (const auto *p=at1::hud_packets::active_pointer; p && at1::hud_packets::current(*p)) {
            const auto xyz=[](const Vertex &a) {return std::uint64_t(a.x)|(std::uint64_t(a.y)<<16)|(std::uint64_t(a.z)<<32);};
            if (xyz(v[0])==p->first.actual && xyz(v[1])==p->second.actual) {
                if (b.pointer_count==b.pointer_parts.size()) b.pointer_overflow=true;
                else b.pointer_parts[b.pointer_count++]={std::uint32_t(b.prims.size()/kPrimWords),p->first};
            }
        }
        if (const auto *p=at1::hud_packets::active_portrait; p && p->first.portrait.invocation &&
            at1::hud_packets::current(*p)) {
            const auto xyz=[](const Vertex &a) {return std::uint64_t(a.x)|(std::uint64_t(a.y)<<16)|(std::uint64_t(a.z)<<32);};
            if (xyz(v[0])==p->first.actual && xyz(v[1])==p->second.actual) {
                if (b.portrait_count==b.portraits.size()) b.portrait_overflow = true;
                else b.portraits[b.portrait_count++] = {std::uint32_t(b.prims.size()/kPrimWords),p->first};
            }
        }
    }
    if (at1::hud_packets::active_scene_party && g_pc_scene && prim==6 && count==2 &&  !q38_neighbour) {
        if (const auto part=scene_party_sprite(v,unsigned(b.prims.size()/kPrimWords))) {
            // One stock member, not a complete-party finish. Draw unchanged.
            if (b.party_count==b.party.size()) b.party_overflow=true;
            else b.party[b.party_count++]=*part;
        }
    }
    if (g_pc_scene &&  q38_neighbour) append_fringe_neighbour(b,rec,q38_neighbour,std::move(fringe_proof),st);
    else append_batch_shape(b,rec);
    if (const auto *tip=at1::hud_packets::active_dialogue_tip; tip && g_pc_scene && prim==6 && count==2 &&
        !q38_neighbour && at1::hud_packets::current(*tip)) [[unlikely]] {
        const auto xyz=[](const Vertex &a) {return std::uint64_t(a.x)|(std::uint64_t(a.y)<<16)|(std::uint64_t(a.z)<<32);};
        if (xyz(v[0])==tip->first.actual && xyz(v[1])==tip->second.actual)
            b.actor_tip={tip->first.frame,tip->first.scene_invocation,tip->first.owner,
                         std::uint32_t(b.prims.size()/kPrimWords-1)};
    }
    static_assert(kPrimWords==28&&kSetupWords==40);
    if(at1_scene_provenance::active.claim&&!g_hd.enabled())
        at1_scene_provenance::gpu_shape(g_serial,b.prims.begin+b.prims.size()-kPrimWords,rec[1]&kKindMask);
    if(hse_key)
        hse::raster_append(*hse_key,g_serial,b.prims.begin+b.prims.size()-kPrimWords,rec[1]&kKindMask);
    b.minx = std::min(b.minx, minx);
    b.miny = std::min(b.miny, miny);
    b.maxx = std::max(b.maxx, maxx);
    b.maxy = std::max(b.maxy, maxy);
    if (b.prims.size() >= kPrimWords * 65536) {
        g_why = kWhySize;
        emit_all();
    }
    return true; // the ordered batch owns this primitive
}

void draw(const State &st, const Vertex *v, int count) {
    draw_impl(st,v,count);
}


void draw_world_geometry(const State &state,const scene_source::WorldDraw &source) {
    if (!g_pc_scene || !scene_source::valid(source))
        throw std::logic_error("invalid persistent scene submission");
    // Bind the current native target and immutable source material before drawing.
    emit_all();
    hw::SceneWorldDraw draw;
    draw.object=source;
    const std::uint64_t attr=source.prim;
    const auto &material=state.ctx[(attr>>9)&1u];
    make_setup(state,attr,draw.setup.data(),&material);
    make_mip(state,attr,draw.mipmaps.data(),&material);
    draw.color_resource=material.native_color;draw.depth_resource=material.native_depth;
    {
        const auto *s=draw.setup.data();
        const auto image=source.image_source ? source.image_source :
            source.material ? source.material->image_source : scene_source::ImageSource{};
        const auto palette=source.palette_source ? source.palette_source :
            source.material ? source.material->palette_source : scene_source::PaletteSource{};
        const auto &mips=source.image_source ? source.mip_sources :
            source.material ? source.material->mip_sources : source.mip_sources;
        draw.native_image=bind_native_image(s,draw.mipmaps.data(),image,palette,mips);
        if(!draw.native_image && (s[0]&2u))
            throw std::logic_error("textured world draw has no native image resource");
    }
    draw.xy_offset={std::uint32_t(material.xyoffset)&65535u,
                    std::uint32_t(material.xyoffset>>32)&65535u};
    const auto flags=draw.setup[0];
    if ((source.geometry->topology==scene_source::WorldTopology::triangles ||
         source.geometry->topology==scene_source::WorldTopology::strip ||
         source.geometry->topology==scene_source::WorldTopology::fan) &&
        (flags&(2u|8u|64u|512u|16384u))==(2u|512u|16384u) &&
        ((draw.setup[7]>>8)&2u) && (draw.setup[14]<=2 || draw.setup[14]==0x0au)) {
        draw.static_texture=bool(draw.native_image);
    }
    if ((attr&16u) && g_hd.enabled()) try {
        hd_bind_sources();
        const at1::hd::Request request{material.tex0,state.texa,material.clamp,
            ((material.tex1>>2)&7u)!=0 && ((material.tex1>>6)&7u)>=2};
        const auto region=replacement::source_region(request.tex0,request.clamp);
        const auto width=region.width?region.width:1u<<((request.tex0>>26)&15u);
        const auto height=region.height?region.height:1u<<((request.tex0>>30)&15u);
        if (draw.native_image) if (auto image=g_hd.lookup_native(request,*draw.native_image)) {
            if (image->width<width || image->height<height || image->width%width || image->height%height)
                g_hd.refuse();
            else {
                draw.replacement=std::move(image);
                draw.replacement_rect={region.x,region.y,width,height};
                draw.replacement_generation=g_hd.generation();
                g_hd.count_draw(1);
            }
        }
    } catch (const std::bad_alloc &) {
        g_hd.refuse();
    }
    hw::scene_position(static_cast<std::uint32_t>(g_commands.size()));
    hw::scene_world_draw(draw);

}

void retire_world_geometry(std::uint32_t begin,std::uint32_t bytes) {
    // Finish prior ordered source-value preparation before removing its live
    // resource key. Retained frame leases continue to own the encoded buffers.
    flush_all();
    hw::scene_world_retire_range(begin,bytes);
}

void prepare_world_geometry(const scene_source::WorldMeshResource &source) {
    hw::scene_world_prepare(source);
}

void prepare_world_uv(const std::shared_ptr<scene_source::WorldUvValue> &value) {
    emit_all();
    hw::scene_position(static_cast<std::uint32_t>(g_commands.size()));
    hw::scene_world_uv_prepare(value);
}

bool resolve_world_uv(std::span<const std::shared_ptr<scene_source::WorldUvValue>> values,
                      std::span<std::array<std::uint32_t,2>> result) {
    // Save-state boundary only. Submit every preceding native value before
    // the renderer materializes the remaining retained UV slots and reads them.
    flush_all();
    submit();
    return hw::scene_world_uv_resolve(values,result);
}

namespace {
#include "native_image_ingress.inc"
}

void upload_surface_rgb24(std::uint64_t resource,unsigned width,unsigned height,std::span<const std::uint8_t> rgb) {
    if (!resource || !width || !height || width>2048 || height>2048 || rgb.size()!=std::size_t(width)*height*3)
        throw std::invalid_argument("invalid native surface RGB image");
    auto image=std::make_shared<at1::hd::Image>();
    image->width=width;image->height=height;image->format=4;
    std::vector<std::uint32_t> pixels(std::size_t(width)*height);
    for (std::size_t i=0;i<pixels.size();++i)
        pixels[i]=std::uint32_t(rgb[3*i])|(std::uint32_t(rgb[3*i+1])<<8)|(std::uint32_t(rgb[3*i+2])<<16);
    image->blocks=std::move(pixels);
    flush_all();
    hw::scene_position(static_cast<std::uint32_t>(g_commands.size()));
    hw::scene_surface_rgb24(resource,width,height,std::move(image));
}

void publish_image(const at1_tim2_transfer::Upload &source) {
    if(!source.valid())throw std::logic_error("invalid authored image resource");
    flush_all();
    if(!g_pc_scene || source.width>2048 || source.height>2048 ||
       !g_native_images.upload({source.source.object,source.source.part,source.source.bank},
                              {source.width,source.height,source.format},source.pixels))
        throw std::runtime_error("Cannot publish native image resource");
    if(++g_image_publications==64) {
        std::erase_if(g_image_bindings,[](const auto &entry){return entry.second.expired();});
        std::erase_if(g_palette_views,[](const auto &entry){return entry.second.expired();});
        g_image_publications=0;
    }
}

void retire_images(std::uint64_t object) {
    // Queued draws capture their immutable leases before the source object
    // can be retired or published again with a new revision.
    flush_all();
    if(object)g_native_images.release_object(object);
    else g_native_images.release_if([](const auto &key){return !(key.object&at1_tim2_transfer::kNativeSourceBit);});
    std::erase_if(g_image_bindings,[](const auto &entry){return entry.second.expired();});
}

bool select_palette(const scene_source::PaletteSource &source) {
    if(!source)return false;
    const auto &key=source.image;
    const auto image=g_native_images.find({key.object,key.part,key.bank});
    if(!image)return false;
    const auto identity=palette_view_key(*image,source);
    if(g_palette_selection==identity)return true;
    auto palette=g_native_images.load_palette(g_image_palette,*image,palette_patch(source));
    if(!palette)return false;
    if(palette!=g_image_palette) {
        emit_all();g_image_palette=std::move(palette);
    }
    g_palette_selection=identity;
    return true;
}

void image_state(ps2::state::Stream &state) {
    // The inherited native palette is a value in its own right. It can have
    // defined entries from several retired source images, so serializing the
    // current source registry (or rebuilding a fully valid physical CLUT)
    // cannot reconstruct it. Keep its samples and validity with this owner.
    bool has_palette=state.saving() && bool(g_image_palette);
    std::array<std::uint32_t,512> palette{};
    std::array<std::uint32_t,16> valid{};
    if(has_palette) {
        palette=g_image_palette->entries;
        for(unsigned i=0;i<512;++i)if(g_image_palette->valid[i])valid[i/32]|=1u<<(i%32);
    }
    auto images=state.saving() ? g_native_images.snapshot() : std::vector<owned_image::SavedImage>{};
    state.tag("images");
    state.vec(images,[&](auto &image) {
        state.pod(image.source);state.pod(image.layout);state.vec(image.pixels);
        const at1_tim2_transfer::SourceIdentity key{image.source.object,image.source.part,image.source.bank};
        const auto bits=owned_image::bits_per_sample(image.layout.format);
        if(!key || !key.valid() || !bits || !image.layout.width || !image.layout.height ||
           image.layout.width>2048 || image.layout.height>2048 ||
           (std::uint64_t(image.layout.width)*image.layout.height*bits+7)/8!=image.pixels.size())
            throw std::runtime_error("invalid native image snapshot");
    });
    state.pod(has_palette);
    if(has_palette) {state.pod(palette);state.pod(valid);}
    if(state.loading()) {
        g_native_images.restore(images);g_image_bindings.clear();g_palette_views.clear();g_palette_selection.reset();
        g_image_palette.reset();
        if(has_palette) {
            std::bitset<512> mask;
            for(unsigned i=0;i<512;++i)mask[i]=bool(valid[i/32]&(1u<<(i%32)));
            g_image_palette=g_native_images.intern_palette(palette,mask);
        }
    }
}

void restore_display(const ::at1::display_resources::Turn *turn) {
    g_native_display=turn ? std::optional{*turn} : std::nullopt;
    std::array<hw::SceneSurfaceBinding,2> bindings{};
    if(turn)for(unsigned bank=0;bank<2;++bank)
        bindings[bank]={turn->resources->colors[bank].value,turn->resources->depth.value,
            PSMCT24,PSMZ16S,
            turn->resources->spec.width,turn->resources->spec.height};
    hw::scene_surface_bindings(bindings);
}

void publish_display(const ::at1::display_resources::Turn &turn) {
    namespace source=::at1::display_resources;
    if(!turn.resources || turn.draw_bank>1 || turn.present_bank!=(turn.draw_bank^1u) ||
       turn.resources->spec!=source::SurfaceSpec{640,448,source::ColorFormat::rgb8,source::DepthFormat::unsigned16} ||
       turn.viewport!=source::Viewport{0,0,640,448})
        throw std::logic_error("invalid authored display resource");
    flush_all();
    restore_display(&turn);
    const auto bindings=hw::scene_surface_bindings();
    const auto &target=bindings[turn.draw_bank];
    hw::SceneBatch clear{};
    std::array<std::uint32_t,kSetupWords> setup{};
    std::array<std::uint32_t,kPrimWords> rectangle{};
    setup[0]=512u|2048u; // depth write, clamped unblended color
    setup[2]=(target.width+63)/64;setup[3]=target.psm;
    setup[6]=target.zpsm;setup[7]=1u<<8; // always pass depth
    setup[10]=639u<<16;setup[11]=447u<<16;setup[23]=65535u;setup[24]=~0u;
    rectangle[1]=1;rectangle[3]=639u|(447u<<16);
    rectangle[6]=f2u(640.0f);rectangle[7]=f2u(448.0f);
    rectangle[11]=255u<<8;rectangle[13]=turn.clear.rgba;
    rectangle[20]=f2u(1.0f);rectangle[24]=turn.clear.depth;
    clear.prims=rectangle.data();clear.prim_count=turn.clear.enabled ? 1 : 0;
    clear.setups=setup.data();clear.setup_count=1;
    clear.fbw=setup[2];clear.fpsm=target.psm;clear.zpsm=target.zpsm;
    clear.zte=clear.zwrite=true;clear.maxx=639;clear.maxy=447;
    clear.frame=frame_count();clear.input_source=ps2::gs::input_source_frame();
    clear.color_resource=target.color;clear.depth_resource=target.depth;
    clear.initialize_surfaces=turn.initializing;
    hw::scene_position(static_cast<std::uint32_t>(g_commands.size()));
    hw::scene_display_target(clear);
    if(!turn.clear.enabled)return;
    hw::scene_batch(clear,false);

}

static bool authored_scene_frontier() {
    if (!g_pc_scene || g_mode==Mode::off || !hw::scene_authored_room()) return false;
    // Complete preceding native batches before appending the authored group.
    if (!g_batch.prims.empty() || !g_batch.scene_only.empty())
        flush_all();
    hw::scene_position(static_cast<std::uint32_t>(g_commands.size()));
    return true;
}

bool draw_authored_scene(const ::at1::effect_author::Group &group) {
    if (!authored_scene_frontier()) return false;
    return hw::append_authored_scene(hw::scene_attachment(),group);
}

void flush() {
    if (g_mode == Mode::off) return;
    flush_all();
    submit();
    g_hd.publish_ready();
    wt::frame();

    if (g_hd.enabled() && frame_count() % 300 == 0) g_hd.report();

    if (g_batch_log) {
        std::uint32_t runs = 0, prims = 0;
        for (int w = 0; w < kWhys; ++w) runs += g_why_runs[w], prims += g_why_prims[w];
        if (runs) {
            std::fprintf(stderr, "[batch] frame %llu: %u runs, %u shapes, ended by:", static_cast<unsigned long long>(frame_count()), runs, prims);
            for (int w = 0; w < kWhys; ++w)
                if (g_why_runs[w]) std::fprintf(stderr, " %s %u (%u shapes)", kWhyName[w], g_why_runs[w], g_why_prims[w]);
            std::fprintf(stderr, "\n");
        }
        for (int w = 0; w < kWhys; ++w) g_why_runs[w] = g_why_prims[w] = 0;
    }

}

void wait_idle() {
    flush_all();
    submit();
    post::drain();
    bool done = false;
    At1HalQueueWorkDoneCallbackInfo cb = AT1_HAL_QUEUE_WORK_DONE_CALLBACK_INFO_INIT;
    cb.callback = [](At1HalQueueWorkDoneStatus, At1HalStringView, void *flag) { *static_cast<bool *>(flag) = true; };
    cb.userdata1 = &done;
    at1HalQueueOnSubmittedWorkDone(g_queue, cb);
    wait_until(done);
}

#include "native_surface_capture.inc"

void stats() {
    if (g_wave_native_only_joined)
        std::fprintf(stderr,"[gpu] grouped %llu native-only surface strips without GS raster cuts\n",
                     static_cast<unsigned long long>(g_wave_native_only_joined));
    const auto hud_accepted = g_hud_accepted.load(std::memory_order_relaxed);
    const auto hud_refused = g_hud_refused.load(std::memory_order_relaxed);
    if(hud_accepted || hud_refused)
        std::fprintf(stderr,"[native-hud] admitted=%llu refused=%llu (draw admission, not present count)\n",
            static_cast<unsigned long long>(hud_accepted),static_cast<unsigned long long>(hud_refused));
    if (g_mode == Mode::off) return;

    g_hd.report();
    const auto resident_hits=g_resident_hits.load(std::memory_order_relaxed);
    const auto resident_cold=g_resident_cold.load(std::memory_order_relaxed);
    const auto resident_skipped=g_resident_host_bytes_skipped.load(std::memory_order_relaxed);
    if(resident_hits || resident_cold)
        std::fprintf(stderr,"[native-hd-gpu] resident_hits=%llu cold_copies=%llu host_upload_bytes_skipped=%llu (encoded)\n",
            static_cast<unsigned long long>(resident_hits),static_cast<unsigned long long>(resident_cold),
            static_cast<unsigned long long>(resident_skipped));
    std::fprintf(stderr, "[gpu] %llu submits, dispatches:", static_cast<unsigned long long>(g_submits));
    for (int i = 0; i < kPipelines; ++i) std::fprintf(stderr, " %s %llu", kEntryPoints[i], static_cast<unsigned long long>(g_dispatches[i]));
    std::fprintf(stderr, "\n");
    std::fprintf(stderr, "[gpu] live submission limit=%u capture limit=%u oldest-fence waits=%llu partial-completions=%llu\n",
                 LiveSubmissions::limit(), LiveSubmissions::capture_limit,
                 static_cast<unsigned long long>(g_live_submissions.waits.load(std::memory_order_relaxed)),
                 static_cast<unsigned long long>(g_live_submissions.partial_retirements.load(std::memory_order_relaxed)));
    std::fprintf(stderr, "[gpu] mipmaps: %llu setups (%llu shapes) read levels above 0, %llu setups (%llu shapes) only pick the filter per pixel\n",
                 static_cast<unsigned long long>(g_mip_setups), static_cast<unsigned long long>(g_mip_shapes), static_cast<unsigned long long>(g_filter_setups),
                 static_cast<unsigned long long>(g_filter_shapes));
}

void configure_surface() {
    require_live_device();
    post::drain();  // no present of the old swap chain may be in flight
    motion::clear();
    g_retained_presented.store(false, std::memory_order_relaxed);
    if (g_surface_width > g_video_limits.maxTextureDimension2D || g_surface_height > g_video_limits.maxTextureDimension2D) {
        std::fprintf(stderr, "[video] drawable %ux%u exceeds granted maxTextureDimension2D=%u; choose a smaller client size/desktop mode\n",
                     g_surface_width, g_surface_height, g_video_limits.maxTextureDimension2D);
        std::exit(EXIT_FAILURE);
    }
    const auto aspect = ::at1::camera::drawable_aspect(int(g_surface_width), int(g_surface_height), g_options.widescreen);
    ::at1::camera::request_aspect(aspect);
    std::fprintf(stderr, "[video] GPU drawable %ux%u; scene aspect %d:%d; guest grid %ux\n",
                 g_surface_width, g_surface_height, aspect.width, aspect.height, g_scale);
    At1HalSurfaceConfiguration config = AT1_HAL_SURFACE_CONFIGURATION_INIT;
    config.device = g_device;
    config.format = g_surface_format;
    config.usage = At1HalTextureUsage_RenderAttachment;
    config.width = std::max(g_surface_width, 1u);
    config.height = std::max(g_surface_height, 1u);
    config.presentMode = g_present_mode;
    config.alphaMode = At1HalCompositeAlphaMode_Auto;
    config.usage |= g_present_capture.extra_usage();
    if (g_frame_latency) config.maximumFrameLatency = g_frame_latency;
    require_live_device();
    at1HalSurfaceConfigure(g_surface, &config);
}

const char *present_mode_name(At1HalPresentMode mode) {
    switch (mode) {
    case At1HalPresentMode_Fifo: return "Fifo";
    case At1HalPresentMode_FifoRelaxed: return "FifoRelaxed";
    case At1HalPresentMode_Immediate: return "Immediate";
    case At1HalPresentMode_Mailbox: return "Mailbox";
    default: return "?";
    }
}

// Matches the public player-settings ordinal. Auto never selects an unoffered
// mode. An unavailable preference tolerated at boot remains reversible.
constexpr std::array kWindowPresentModes{At1HalPresentMode_Undefined, At1HalPresentMode_Fifo,
    At1HalPresentMode_Mailbox, At1HalPresentMode_Immediate, At1HalPresentMode_FifoRelaxed};
static At1HalPresentMode choose_surface_mode(const At1HalSurfaceCapabilities &caps, int request, bool allow_auto) {
    const auto offered = [&](At1HalPresentMode mode) {
        for (std::size_t i=0;i<caps.presentModeCount;++i) if(caps.presentModes[i]==mode) return true;
        return false;
    };
    if (request<0 || request>=int(kWindowPresentModes.size())) return At1HalPresentMode_Undefined;
    if (request && offered(kWindowPresentModes[request])) return kWindowPresentModes[request];
    if (request && !allow_auto) return At1HalPresentMode_Undefined;
    // Default never opts into tearing. Immediate and relaxed FIFO remain
    // explicit requests, not a fallback or evidence of physical VRR.
    for (const auto mode:{At1HalPresentMode_Mailbox,At1HalPresentMode_Fifo})
        if (offered(mode)) return mode;
    return At1HalPresentMode_Undefined;
}

static std::uint64_t scene_copy_pitch(native_video::SceneExtent extent) {
    return (std::uint64_t(extent.width)*4+255)&~255ull;
}

static bool scene_extent_fits(native_video::SceneExtent extent) {
    const auto limit=std::min(g_video_limits.maxBufferSize,g_video_limits.maxStorageBufferBindingSize);
    return extent.width && extent.height && extent.width<=g_video_limits.maxTextureDimension2D &&
        extent.height<=g_video_limits.maxTextureDimension2D && scene_copy_pitch(extent)<=limit/extent.height;
}

static bool window_scene_extents_fit(std::uint32_t width, std::uint32_t height, int percent) {
    // Admit both the original 4:3 movie source and the configured scene aspect.
    for (const auto aspect : {::at1::camera::classic_aspect, ::at1::camera::drawable_aspect(int(width),int(height),g_options.widescreen)}) {
        const auto view = native_video::fit(int(width), int(height), aspect);
        if (!scene_extent_fits(native_video::scene_extent(view.width, view.height, percent))) return false;
    }
    return true;
}

// Physical storage belongs to the configured drawable, not to a source DAR,
// guest bank, or proof of initialized pixels. A movie may still leave a real
// classic reader on the other bank; keep its normal clear/admission rules.
static bool prepare_surface(const SurfaceTarget &target) {
    if (g_surface) {
        // init and attach must refer to the same native window, not merely two
        // compatible windows. Dimensions may change while startup compiles.
        const bool same = target.kind == g_surface_target.kind && target.display == g_surface_target.display &&
                          target.window == g_surface_target.window && target.surface == g_surface_target.surface;
        if (!same) std::fprintf(stderr, "[gpu] surface attach refused: target differs from startup surface\n");
        return same;
    }
    At1HalNativeSurfaceKind kind{};
#if defined(_WIN32)
    if (target.kind != SurfaceTarget::Win32) {
        std::fprintf(stderr, "[gpu] surface attach refused: expected Win32 target, kind=%d\n", int(target.kind));
        return false;
    }
    kind = At1HalNativeSurfaceKind_Win32;
#elif defined(__APPLE__)
    if (target.kind != SurfaceTarget::Metal || !target.surface) return false;
    kind = At1HalNativeSurfaceKind_Metal;
#else
    if (target.kind == SurfaceTarget::X11) kind = At1HalNativeSurfaceKind_Xlib;
    else if (target.kind == SurfaceTarget::Wayland) kind = At1HalNativeSurfaceKind_Wayland;
    else return false;
#endif
    const At1HalSurfaceDescriptor sd{kind, target.display, target.surface, target.window};
    g_surface = at1HalCreateSurface(g_instance, &sd);
    if (!g_surface) {
        std::fprintf(stderr, "[gpu] surface attach refused: createSurface failed (%ux%u)\n", target.width, target.height);
        return false;
    }
    g_surface_target = target;
    return true;
}

bool attach_surface(const SurfaceTarget &target) {
    if (g_mode != Mode::primary || !g_device) {
        std::fprintf(stderr, "[gpu] surface attach refused: mode=%d device=%s\n", int(g_mode), g_device ? "ready" : "absent");
        return false;
    }
    if (!g_surface) {
        std::fprintf(stderr, "[gpu] surface attach refused: native window was not selected during adapter startup\n");
        return false;
    }
    post::drain();
    if (!prepare_surface(target)) return false;
    At1HalSurfaceCapabilities caps = AT1_HAL_SURFACE_CAPABILITIES_INIT;
    if (!surface_capabilities(g_adapter, caps)) {
        at1HalSurfaceCapabilitiesFreeMembers(caps);
        at1HalSurfaceRelease(g_surface);
        g_surface = nullptr;
        return false;
    }
    g_surface_format = caps.formats[0];
    for (std::size_t i = 0; i < caps.formatCount; ++i)
        if (caps.formats[i] == At1HalTextureFormat_BGRA8Unorm || caps.formats[i] == At1HalTextureFormat_RGBA8Unorm) {
            g_surface_format = caps.formats[i];
            break;
        }
    g_present_capture.configure(caps.usages, g_surface_format);
    g_boot_present_request = 0;
    if (std::string want = os::env("PS2_PRESENT_MODE"); !want.empty()) {
        for (char &c : want) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        const At1HalPresentMode asked = want == "fifo" ? At1HalPresentMode_Fifo : want == "relaxed" ? At1HalPresentMode_FifoRelaxed : want == "mailbox" ? At1HalPresentMode_Mailbox : want == "immediate" ? At1HalPresentMode_Immediate : At1HalPresentMode_Undefined;
        g_boot_present_request=int(std::find(kWindowPresentModes.begin(),kWindowPresentModes.end(),asked)-kWindowPresentModes.begin());
        if ((want != "auto" && !g_boot_present_request) ||
            (g_boot_present_request && choose_surface_mode(caps,g_boot_present_request,false)==At1HalPresentMode_Undefined))
            std::fprintf(stderr, "[gpu] PS2_PRESENT_MODE=%s unavailable; using Auto policy\n", want.c_str());
    }
    g_present_mode = choose_surface_mode(caps,g_boot_present_request,true);
    if (g_present_mode == At1HalPresentMode_Undefined) {
        std::fprintf(stderr, "[gpu] surface attach refused: no supported presentation mode for the request\n");
        at1HalSurfaceCapabilitiesFreeMembers(caps);
        at1HalSurfaceRelease(g_surface);
        g_surface = nullptr;
        return false;
    }
    const auto latency_request = os::env("PS2_FRAME_LATENCY");
    g_frame_latency = latency_request.size() == 1 && latency_request[0] >= '0' && latency_request[0] <= '8'
                      ? static_cast<std::uint32_t>(latency_request[0] - '0') : 0;
    {
        std::string offers;
        for (std::size_t i = 0; i < caps.presentModeCount; ++i) offers += std::string(i ? ", " : "") + present_mode_name(caps.presentModes[i]);
        std::fprintf(stderr, "[gpu] presenting with %s (the surface offers %s), frame latency %s\n", present_mode_name(g_present_mode), offers.c_str(),
                     g_frame_latency ? std::to_string(g_frame_latency).c_str() : "default");
    }
    at1HalSurfaceCapabilitiesFreeMembers(caps);
    g_surface_width = target.width;
    g_surface_height = target.height;
    configure_surface();

    At1HalShaderModuleDescriptor md = AT1_HAL_SHADER_MODULE_DESCRIPTOR_INIT;
    md.code = view(kBlitShader);
    At1HalShaderModule module = at1HalCompileShader(g_device, &md);
    At1HalBindGroupLayoutEntry le[2] = {AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT, AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT};
    le[0].binding=1;le[0].visibility=At1HalShaderStage_Fragment;le[0].buffer.type=At1HalBufferBindingType_Uniform;
    le[1].binding=2;le[1].visibility=At1HalShaderStage_Fragment;
    le[1].texture.sampleType=At1HalTextureSampleType_UnfilterableFloat;
    le[1].texture.viewDimension=At1HalTextureViewDimension_2D;
    At1HalBindGroupLayoutDescriptor ld=AT1_HAL_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    ld.entryCount=2;ld.entries=le;
    At1HalBindGroupLayout layout=at1HalDeviceCreateBindGroupLayout(g_device,&ld);
    At1HalPipelineLayoutDescriptor pld = AT1_HAL_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    pld.bindGroupLayoutCount = 1;
    pld.bindGroupLayouts = &layout;
    At1HalPipelineLayout pipeline_layout = at1HalDeviceCreatePipelineLayout(g_device, &pld);
    At1HalColorTargetState color = AT1_HAL_COLOR_TARGET_STATE_INIT;
    color.format = g_surface_format;
    At1HalFragmentState fragment = AT1_HAL_FRAGMENT_STATE_INIT;
    fragment.module = module;
    fragment.entryPoint = view("fs");
    fragment.targetCount = 1;
    fragment.targets = &color;
    At1HalRenderPipelineDescriptor rd = AT1_HAL_RENDER_PIPELINE_DESCRIPTOR_INIT;
    rd.layout = pipeline_layout;
    rd.vertex.module = module;
    rd.vertex.entryPoint = view("vs");
    rd.fragment = &fragment;
    g_blit = at1HalDeviceCreateRenderPipeline(g_device, &rd);
    at1HalShaderModuleRelease(module);
    at1HalPipelineLayoutRelease(pipeline_layout);
    g_blit_params = make_buffer(32, At1HalBufferUsage_Uniform | At1HalBufferUsage_CopyDst);
    post::g_blit_valid = false;
    if (g_blit_layout) at1HalBindGroupLayoutRelease(g_blit_layout);
    g_blit_layout = layout;
    if (!g_blit || !g_blit_params) {
        std::fprintf(stderr,"[gpu] surface attach refused: blit pipeline creation failed\n");
        return false;
    }
    // The first authored HUD must not compile shaders inside a queue message.
    // Resolve the attachment format and prepare both window compositors here.
    if (g_window_format != g_surface_format) {
        encounter::retirements={};
        g_pending_encounter_base={};
        g_window_pictures.reset();
        g_picture.window={};
        for (auto &source:g_delayed_sources) source.picture.window={};
        motion::clear();
        if (g_window_pipeline) at1HalRenderPipelineRelease(g_window_pipeline);
        if (g_window_layout) at1HalBindGroupLayoutRelease(g_window_layout);
        g_window_pipeline = nullptr;
        g_window_layout = nullptr;
        g_window_format = g_surface_format;
    }
    const auto begin = std::chrono::steady_clock::now();
    const bool window_ready = make_window_ui_pipeline();
    const auto ms = std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count();
    std::fprintf(stderr,"[gpu] window UI pipeline prepared in %.2f ms (%s)\n",ms,window_ready ? "ready" : "unavailable");
    return true;
}

void resize_surface(std::uint32_t width, std::uint32_t height) {
    if (!g_surface || (width == g_surface_width && height == g_surface_height)) return;
    if (!width || !height || width > g_video_limits.maxTextureDimension2D || height > g_video_limits.maxTextureDimension2D) {
        std::fprintf(stderr,"[video] declined unsupported resized drawable %ux%u\n",width,height);
        return;
    }
    g_surface_width = width;
    g_surface_height = height;
    configure_surface();
}

const char *configure_window_video(std::uint32_t width, std::uint32_t height,
                                   int render_percent, int present_mode, int frame_latency) {
    if (!g_surface || !g_blit || !g_pc_scene || g_device_lost.load(std::memory_order_acquire))
        return "Native renderer unavailable";
    if (!width || !height || width>g_video_limits.maxTextureDimension2D || height>g_video_limits.maxTextureDimension2D)
        return "Drawable exceeds GPU limits";
    int checked=0;
    if (!native_video::render_percent(std::to_string(render_percent).c_str(),checked) || frame_latency<0 || frame_latency>8)
        return "Invalid live presentation setting";
    if (!window_scene_extents_fit(width, height, checked)) return "Render scale exceeds GPU limits";
    At1HalSurfaceCapabilities caps=AT1_HAL_SURFACE_CAPABILITIES_INIT;
    const auto mode=surface_capabilities(g_adapter,caps) ? choose_surface_mode(caps,present_mode,present_mode==g_boot_present_request)
                                                        : At1HalPresentMode_Undefined;
    at1HalSurfaceCapabilitiesFreeMembers(caps);
    if (mode==At1HalPresentMode_Undefined) return "Presentation mode not supported by this surface";

    const auto latency=static_cast<std::uint32_t>(frame_latency);
    const bool reconfigure=width!=g_surface_width || height!=g_surface_height || mode!=g_present_mode || latency!=g_frame_latency;
    if (!reconfigure && checked==g_render_percent) return nullptr;
    motion::clear();
    // Retire the old submission before configuring the swapchain. A scale-only
    // edit never reallocates swapchain images or touches the current picture.
    if (reconfigure) {
        post::drain();
        if (g_device_lost.load(std::memory_order_acquire)) return "Native renderer unavailable";
        g_surface_width=width; g_surface_height=height; g_present_mode=mode; g_frame_latency=latency;
        configure_surface();
    }
    g_render_percent=checked;
    const auto view=native_video::fit(int(width),int(height),::at1::camera::drawable_aspect(int(width),int(height),g_options.widescreen));
    const auto goal=native_video::scene_extent(view.width,view.height,checked);
    std::fprintf(stderr,"[video-live] render_percent=%d target=%ux%u mode=%s latency=%u swapchain=%s\n",
        checked,goal.width,goal.height,present_mode_name(mode),latency,reconfigure?"reconfigured":"unchanged");
    return nullptr;
}

bool has_surface() { return g_surface != nullptr; }

// PS2_PRESENT_LOG=1: once a second, where the window thread spent its time handing pictures to the screen (milliseconds per picture).
// "acquire" is the wait for the next picture of the swap chain: it is long when the graphics chip is still busy with the earlier ones.
struct PresentLog {
    using Clock = std::chrono::steady_clock;
    bool report = std::getenv("PS2_PRESENT_LOG") != nullptr;
    bool on = report || ps2::hitch::on();  // PS2_HITCH_LOG times the steps of every picture too
    Clock::time_point since = Clock::now(), mark = since;
    double flush = 0, acquire = 0, submit = 0, present = 0;
    std::uint32_t pictures = 0;
    void lap(double &into) {
        const auto now = Clock::now();
        into += std::chrono::duration<double, std::milli>(now - mark).count();
        mark = now;
    }
    void picture() {
        if (!report) return;
        ++pictures;
        const auto now = Clock::now();
        const double seconds = std::chrono::duration<double>(now - since).count();
        if (seconds < 1.0) return;
        std::fprintf(stderr, "[present] %u pictures in %.2f s; per picture: flush %.2f ms, acquire %.2f ms, submit %.2f ms, present %.2f ms (%s)\n", pictures, seconds,
                     flush / pictures, acquire / pictures, submit / pictures, present / pictures, present_mode_name(g_present_mode));
        since = now;
        flush = acquire = submit = present = 0;
        pictures = 0;
    }
};

// Getting the next picture of the swap chain can block: on NVIDIA with Wayland the driver waits for the compositor to give a buffer back.
// The HAL adapter requests at most 1 s from acquire; Outdated and Lost mean the swap chain has
// to be made again; Error means it is not configured; Occluded (Metal only) means the window is covered and nothing was acquired.
// A picture that did not come is dropped (the game goes on, the screen keeps the old picture); the swap chain is made again only for
// Outdated, Lost and Error, or after kTimeoutsBeforeReconfigure Timeouts in a row. Every problem (and every wait over kSlowMs) leaves a
// line in the log: the first 20, then every 100th.
constexpr double kSlowMs = 500.0;
constexpr unsigned kTimeoutsBeforeReconfigure = 3;

const char *acquire_status_name(unsigned status) {
    switch (status) {
    case At1HalSurfaceGetCurrentTextureStatus_SuccessOptimal: return "SuccessOptimal";
    case At1HalSurfaceGetCurrentTextureStatus_SuccessSuboptimal: return "SuccessSuboptimal";
    case At1HalSurfaceGetCurrentTextureStatus_Timeout: return "Timeout";
    case At1HalSurfaceGetCurrentTextureStatus_Outdated: return "Outdated";
    case At1HalSurfaceGetCurrentTextureStatus_Lost: return "Lost";
    case At1HalSurfaceGetCurrentTextureStatus_Error: return "Error";
    case At1HalSurfaceGetCurrentTextureStatus_Occluded: return "Occluded";
    default: return "unknown";
    }
}

// Notes one acquire (status and how long it took); returns true when the swap chain should be configured again.
bool note_acquire(unsigned status, double ms) {
    static unsigned problems = 0, timeouts_in_row = 0;
    const bool success = status == At1HalSurfaceGetCurrentTextureStatus_SuccessOptimal || status == At1HalSurfaceGetCurrentTextureStatus_SuccessSuboptimal;
    timeouts_in_row = status == At1HalSurfaceGetCurrentTextureStatus_Timeout ? timeouts_in_row + 1 : 0;
    bool reconfigure = false;
    if (!success) {
        reconfigure = status != At1HalSurfaceGetCurrentTextureStatus_Timeout
                      && status != At1HalSurfaceGetCurrentTextureStatus_Occluded
                      ;
        if (timeouts_in_row >= kTimeoutsBeforeReconfigure) {
            reconfigure = true;
            timeouts_in_row = 0;
        }
    }
    if (!success || ms > kSlowMs) {
        if (problems < 20 || problems % 100 == 0)
            std::fprintf(stderr, "[present] getting the next screen picture: status %s after %.0f ms (problem %u)%s%s\n", acquire_status_name(status), ms, problems + 1,
                         success ? "" : ": this picture is dropped", reconfigure ? ", the swap chain is made again" : "");
        ++problems;
    }
    return reconfigure;
}

// PS2_PRESENT_FAKE=<status>:<n> (a test aid) makes every n-th picture answer with that status number (3 Timeout, 4 Outdated, 5 Lost,
// 6 Error) without asking the driver, to check the handling above. Status 0 stands still for 12 s inside the wait instead (a stuck
// driver: the watchdog must say where the window thread is) and then asks the driver as usual.
struct FakeStatus {
    unsigned status = 0, every = 0, count = 0;
    FakeStatus() {
        if (const char *t = std::getenv("PS2_PRESENT_FAKE")) std::sscanf(t, "%u:%u", &status, &every);
    }
    bool hit() { return every && ++count % every == 0; }
};

// Small, deterministic source-frame trace for retail effect QA. It records
// the final source choice, not the candidate gate or a successful swap.
struct SceneAudit {
    std::uint64_t first = 0, last = 0, previous = 0;
    unsigned remaining = 4096;
    static SceneAudit parse(std::string_view text) {
        SceneAudit a;
        const auto comma = text.find(',');
        if (comma == std::string_view::npos || comma == 0 || comma > 20 ||
            comma + 1 == text.size() || text.size() - comma - 1 > 20) return {};
        const auto *mid = text.data() + comma;
        const auto *end = text.data() + text.size();
        const auto lo = std::from_chars(text.data(), mid, a.first);
        const auto hi = std::from_chars(mid + 1, end, a.last);
        if (lo.ec != std::errc{} || hi.ec != std::errc{} || lo.ptr != mid || hi.ptr != end ||
            !a.first || a.last < a.first || a.last - a.first >= a.remaining) return {};
        return a;
    }
    bool take(std::uint64_t frame) {
        if (!first || frame < first || frame > last || frame <= previous || !remaining) return false;
        previous = frame;
        --remaining;
        return true;
    }
};
static bool capture_scene_audit(std::uint64_t frame) {
    static SceneAudit audit = SceneAudit::parse(os::env("PS2_GPU_SCENE_AUDIT"));
    return audit.take(frame);
}
namespace {
bool scene_audit_includes(std::uint64_t frame) {
    static const auto audit = SceneAudit::parse(os::env("PS2_GPU_SCENE_AUDIT"));
    return audit.first && audit.first<=frame && frame<=audit.last;
}
}

static native_video::Rect original_output_rect() {
    return native_video::fit(static_cast<int>(g_surface_width), static_cast<int>(g_surface_height), false);
}

static void audit_scene(std::uint64_t frame, bool sealed, bool non_movie_source,
                        const std::uint32_t (&blit)[8], const char *reason,
                        const std::uint32_t (&detail)[6], const native_video::Rect &candidate) {
    const auto fitted = sealed ? candidate : original_output_rect();
    std::fprintf(stderr, "[at1-scene-audit] frame=%llu route=%s raster=%ux%u viewport=%ux%u fitted=%dx%d+%d,%d wide_source=%u detail=%x,%x,%x,%x,%x,%x reason=%s\n",
                 static_cast<unsigned long long>(frame), sealed ? "native" : "source-import", blit[0], blit[1], blit[5], blit[6],
                 fitted.width, fitted.height, fitted.x, fitted.y,
                 unsigned(non_movie_source), detail[0], detail[1], detail[2], detail[3], detail[4], detail[5], reason);
}


void advance_blank_source(::at1::camera::AspectRatio next_aspect) {
    if (!g_pc_scene || g_hardware_scene_aspect == next_aspect) return;
    // Finish preceding work in its old chart even if a blank scanout has no
    // picture to seal. The next source must agree with the EE producer.
    flush_all();
    const auto view = native_video::fit(int(g_surface_width),int(g_surface_height),next_aspect);
    auto hardware = native_video::scene_extent(view.width,view.height,g_render_percent);
    if (!scene_extent_fits(hardware)) hardware = {};
    native_scene_extent(0,0,g_dense_logical_w,g_dense_logical_h,g_scene_target_wide,hardware,g_options.widescreen,next_aspect);
}

bool seal_pc_scene(const DisplaySource &src,native_video::Rect rect,std::uint32_t (&blit)[8],
                   std::uint64_t source_frame,bool non_movie_source,bool &target_wide,bool,
                   std::optional<::at1::camera::AspectRatio> next_scene_aspect) {
    g_picture.texture_scene=false;g_picture.side_balloon={};g_picture.pointer_geometry.reset();
    const bool audit=capture_scene_audit(source_frame);
    if (!g_pc_scene || !src.native_color) return false;
    hw::scene_party_finish_source(source_frame,target_wide);
    const auto scene=hw::scene_picture({src.native_color,src.width,src.height,source_frame,src.dbx,src.dby,src.halved,src.overlay.active},
        non_movie_source,audit);
    const native_video::SceneExtent produced{scene.width,scene.height};
    bool sealed=false;
    if (scene_extent_fits(produced) && g_blit_layout) {
        hw::scene_position(static_cast<std::uint32_t>(g_commands.size()));
        At1HalBindGroup group=nullptr;
        auto owned=hw::scene_seal_texture([](At1HalTextureView view,void *out) {
            auto &result=*static_cast<At1HalBindGroup *>(out);
            if (g_scene_texture.group && g_scene_texture.texture.view==view) {
                at1HalBindGroupAddRef(g_scene_texture.group);result=g_scene_texture.group;
            } else result=make_blit_group(view);
            return result!=nullptr;
        },&group);
        if (owned) {
            retire_scene_texture();
            g_picture.side_balloon=owned.dialogue;g_picture.pointer_geometry=owned.geometry;
            g_scene_texture={std::move(owned),group};
            blit[0]=produced.width;blit[1]=produced.height;blit[2]=blit[3]=blit[4]=0;
            g_picture.texture_scene=true;sealed=true;
        } else if (group) at1HalBindGroupRelease(group);
    }
    if (!sealed) retire_scene_texture();
    if (audit) audit_scene(source_frame,sealed,non_movie_source,blit,
        sealed ? scene.reason : "native scanout texture unavailable",scene.detail,rect);
    // The completed source retains its chart. The next draw takes the next
    // source's projection and the current host drawable extent.
    const auto next_aspect=next_scene_aspect.value_or(g_options.widescreen ? ::at1::camera::wide_aspect : ::at1::camera::classic_aspect);
    const auto hardware_rect=native_video::fit(int(g_surface_width),int(g_surface_height),next_aspect);
    auto hardware=native_video::scene_extent(hardware_rect.width,hardware_rect.height,g_render_percent);
    if (!scene_extent_fits(hardware)) hardware={};
    const auto size=native_video::scene_extent(rect.width,rect.height,g_render_percent);
    const bool fits=scene_extent_fits(size);
    native_scene_extent(fits?size.width:0,fits?size.height:0,src.width,src.height,
                        target_wide,hardware,g_options.widescreen,next_aspect);
    return sealed;
}

namespace {
void refresh_motion_receipt();
}

bool present(const DisplaySource &src, std::uint64_t source, int aspect_override,
             std::optional<::at1::camera::AspectRatio> next_scene_aspect, std::int64_t ee_time_ns) {
    const auto frame=std::uint64_t(native_pointer_source_frame(source));
    require_live_device();
    if (!g_surface) return false; // headless renderers have no presentation target
    post::drain(); // complete the old blit and surface attempt before reusing its fields
    refresh_motion_receipt();
    hw::scene_motion_audit(motion::trace(frame) ? frame : 0);
    const bool same_picture = g_scheduled_presentation && g_picture.available && source && g_picture.pointer_source == source;
    const auto prior_picture=g_picture.frame;
    const auto prior_timeline=native_pointer_source_timeline(g_picture.pointer_source);
    const auto prior_scene_color=g_scene_texture.texture.color;
    const auto prior_scene_generation=g_scene_texture.texture.generation;
    if (!same_picture) {
        // The scheduled queue barrier normally completes a requested capture
        // first. Direct/non-scheduled callers may still supersede a source.
        g_present_capture.discard(g_picture.capture_frame, "source replaced before capture");
        // Only the exact certified native texture can be held across source
        // ingestion. No second queue of mutable GS scratch, or delayed ACK.
        const bool continuous=g_picture.frame && frame>g_picture.frame && frame-g_picture.frame==1 &&
            native_pointer_source_timeline(source)==native_pointer_source_timeline(g_picture.pointer_source);
        if (!continuous) retire_delayed_sources("retire-cut");
        const bool motion_pending=g_picture.motion_deadline!=PresentationClock::time_point{} && motion::enabled() &&
            host_presentation::source_edge.motion_deadline(g_picture.frame)==g_picture.motion_deadline;
        if (continuous && g_scene_texture.group && g_pending_present_source.load() &&
            (motion_pending || clocked_original(g_picture))) {
            retain_delayed_source();
        } else retire_pending_picture(frame); // supersession is not a failed native attempt
    }
    static PresentLog log;
    const double flush0 = log.flush, acquire0 = log.acquire, submit0 = log.submit, present0 = log.present;
    if (log.on) log.mark = PresentLog::Clock::now();
    flush_all();
    if (log.on) log.lap(log.flush);
    const auto encounter_retired=same_picture ? encounter::Retirement{} : encounter::retirements.take(frame);
    const auto encounter_field=encounter_retired.count>=2 && encounter_retired.count<=3
        ? hw::scene_encounter_field(encounter_retired.target.color_resource) : 0;
    const bool requested_wide = aspect_override < 0 ? g_options.widescreen : aspect_override != 0;
    // The current scene was already recorded in this chart. Resizes fit it
    // without changing its projection; only the next scene takes the new chart.
    const auto world_aspect = g_hardware_scene_wide ? g_hardware_scene_aspect : ::at1::camera::wide_aspect;
    const auto source_aspect = requested_wide ? world_aspect : ::at1::camera::classic_aspect;
    auto rect = native_video::fit(int(g_surface_width), int(g_surface_height), source_aspect);
    std::uint32_t blit[8] = {src.width * g_scale, src.height * g_scale, 0u, 0u, 0u,
                                  static_cast<std::uint32_t>(rect.width), static_cast<std::uint32_t>(rect.height),
                                  native_video::presentation_options(ps2::video_options(), g_render_percent != 0)};
    bool resolved_wide = requested_wide;
    g_picture.aspect = source_aspect;
    g_picture.pc_scene = seal_pc_scene(src, rect, blit, frame, aspect_override == 1, resolved_wide, aspect_override == 0, next_scene_aspect);
    if(!g_picture.pc_scene)throw std::runtime_error("source scanout has no native surface picture");
    // The native scene owns its presentation chart; original source coordinates remain 4:3.
    const bool widescreen = resolved_wide;
    if (!widescreen) g_picture.aspect = ::at1::camera::classic_aspect;
    g_picture.source_viewport_matches = requested_wide == widescreen &&
        (!widescreen || !next_scene_aspect || g_picture.aspect == ::at1::camera::requested_aspect());
    post::drain(); // a flush above may itself have passed new commands to the worker
    std::memcpy(post::g_blit, blit, sizeof blit);  // written by the next submit (its job with the submit thread), before the frame's other writes
    post::g_blit_pending = true;
    g_picture.available = true;
    g_picture.frame = frame;
    g_picture.pointer_source = source;
    if (!same_picture) g_picture.motion_timeline={native_pointer_source_timeline(source),ee_time_ns};
    g_picture.revision = g_retained_revision.fetch_add(1,std::memory_order_relaxed)+1;
    g_picture.motion_deadline={};
    g_picture.original_timing={};
    g_picture.held_world_of=0;
    g_picture.held_world_color=nullptr;
    // The compositor already has these pixels after the first successful
    // present. Give the next two nominal 60 Hz sources room before spending
    // swapchain credit on an idle duplicate. Long idle periods still repeat.
    // Window visibility is independent of DX12 source/blit fusion: Vulkan,
    // Metal and unfused workers need the same retained-picture budget.
    static const bool delay_repeats = [] { const char *v=std::getenv("AT1_DX12_REPEAT_GRACE"); return !v || std::strcmp(v,"0")!=0; }();
    g_picture.repeat_after = delay_repeats && g_scheduled_window_visible
        ? host_presentation::Clock::now() + std::chrono::milliseconds(34) : host_presentation::Clock::time_point{};
    g_window_pictures.seal(frame);
    if (!same_picture) {
        const auto display=at1::window_ui::display();
        g_picture.window={display,g_window_pictures.shown(display),{}};
        const auto &hud=g_picture.window.layers[0];
        const auto epoch=at1::hud_packets::epoch.load(std::memory_order_acquire);
        const encounter::Source field{
            frame,native_pointer_source_timeline(source),epoch,g_scene_texture.texture.encounter_field,
            display,{rect.x,rect.y,int(blit[5]),int(blit[6])},{src.native_color},
            g_picture.texture_scene && g_picture.source_viewport_matches && !src.halved && !src.movie_observed &&
                !src.overlay.active && !g_overlay.on && !g_picture.window.layers[1] && !g_picture.side_balloon &&
                !src.dbx && !src.dby};
        auto preceding=std::exchange(g_pending_encounter_base,{});
        if (preceding.source.applies(field,hud && hud->packet.encounter_base_draws) &&
            (!hud || hud->packet.owner_epoch==epoch))
            g_picture.window.encounter_base=std::move(preceding.layer);
        if (hud && encounter_field && encounter_field==field.field)
            if (const auto lease=encounter::issue(field,encounter_retired,hud->packet); lease.valid())
                g_pending_encounter_base={lease,hud};
    }
    if (!same_picture && scene_audit_includes(frame)) {
        const auto &hud=g_picture.window.layers[0];
        std::fprintf(stderr,"[at1-native-hud-seal] frame=%llu scanout=%llu scene=%u wide=%u hud_frame=%llu hud_epoch=%llu encounter_frame=%llu\n",
            static_cast<unsigned long long>(frame),static_cast<unsigned long long>(src.native_color),
            unsigned(g_picture.pc_scene),unsigned(widescreen),
            static_cast<unsigned long long>(hud?hud->packet.frame:0),
            static_cast<unsigned long long>(hud?hud->packet.owner_epoch:0),
            static_cast<unsigned long long>(g_picture.window.encounter_base?g_picture.window.encounter_base->packet.frame:0));
    }
    // Seal diagnostic provenance at ingest. Never sample the EE clock in a
    // scheduled repeat or from the submit worker. Inline vblank owns the EE.
    g_picture.capture_frame = g_present_capture.armed() ? (frame ? frame : (g_scheduled_presentation ? 0 : frame_count())) : 0;
    if (g_picture.capture_frame) g_present_capture.observe_source(g_picture.capture_frame);
    if (!same_picture) g_picture.capture_deadline = {};
    if (g_scheduled_presentation && g_present_capture.requested(g_picture.capture_frame) &&
        g_picture.capture_deadline == host_presentation::Clock::time_point{})
        g_picture.capture_deadline = host_presentation::Clock::now() + std::chrono::seconds(2);
    g_picture.widescreen = widescreen;
    std::memcpy(g_picture.blit, blit, sizeof blit);
    if (!same_picture && frame && g_picture.texture_scene && !src.halved && !src.movie_observed &&
        g_picture.source_viewport_matches && !g_present_capture.armed() && !g_overlay.on) {
        g_picture.original_timing=host_presentation::source_edge.original_timing(frame);
    }
    if (!same_picture && frame && g_picture.texture_scene && !src.halved && !src.movie_observed &&
        g_picture.motion_timeline.time_ns>=0 && g_picture.source_viewport_matches && motion::enabled() &&
        host_presentation::source_edge.motion_deadline(frame)!=PresentationClock::time_point{} &&
        motion_window_endpoint(g_picture,at1::window_ui::display())) {
        // The renderer proves only the scene below the window HUD. The
        // window owner separately admits the sample-held layer per pair.
        ++motion::offered;
        if (g_scene_texture.texture.motion_candidate==frame) {
            g_picture.motion_deadline=host_presentation::source_edge.motion_deadline(frame);
            motion::request=frame;
            motion::layout=ps2::gs::authored_scene::layout.load(std::memory_order_acquire);
        } else {
            ++motion::no_candidate;
            if (prior_picture && frame>prior_picture && frame-prior_picture==1 && prior_timeline==g_picture.motion_timeline.epoch &&
                prior_scene_color && prior_scene_color==g_scene_texture.texture.color &&
                prior_scene_generation==g_scene_texture.texture.generation) {
                g_picture.motion_deadline=host_presentation::source_edge.motion_deadline(frame);
                g_picture.held_world_of=prior_picture;
                g_picture.held_world_color=prior_scene_color;
            }
        }
    }
    if (!motion::enabled() && (motion::recipe || motion::right.binding() || motion::future_count)) motion::clear();
    if (!same_picture && motion::trace(frame)) [[unlikely]] {
        const auto &hud=g_picture.window.layers.front();
        std::fprintf(stderr,"[motion-ingest] frame=%llu prior=%llu same_color=%u same_generation=%u viewport=%u"
            " texture=%u candidate=%llu held_of=%llu hud_epoch=%llu modal=%u deadline=%lld ee=%lld\n",
            (unsigned long long)frame,(unsigned long long)prior_picture,
            unsigned(prior_scene_color==g_scene_texture.texture.color),
            unsigned(prior_scene_generation==g_scene_texture.texture.generation),unsigned(g_picture.source_viewport_matches),
            unsigned(g_picture.texture_scene),(unsigned long long)g_scene_texture.texture.motion_candidate,
            (unsigned long long)g_picture.held_world_of,(unsigned long long)(hud ? hud->packet.owner_epoch : 0),
            unsigned(bool(g_picture.window.layers[1])),(long long)motion::ns(g_picture.motion_deadline),(long long)ee_time_ns);
    }
        if (log.on) log.lap(log.flush);
    const bool original=g_scheduled_presentation && !same_picture && clocked_original(g_picture);
    if (g_scheduled_presentation) {
        if (!same_picture) g_pending_present_source.store(source);
        const bool original_early=original && PresentationClock::now()<original_surface_deadline(g_picture);
        // An open slot can show the scene in the same ordered GPU submit. Do
        // not drain that job on the host just to create a blit-only submit.
        // A captured source still owns its bounded deadline and exact token;
        // only the independently scheduled midpoint requires a separate slot.
        if (g_picture.motion_deadline!=PresentationClock::time_point{} || original_early ||
            g_delayed_count || !g_scheduled_surface_visible || !g_surface_width || !g_surface_height ||
            !host_presentation::source_edge.eligible(frame) || !can_post()) {
            if (tail_trace::includes(frame)) {
                const auto now=tail_trace::Clock::now();
                const unsigned flags=unsigned(g_scheduled_surface_visible) | unsigned(g_surface_width && g_surface_height)<<1 |
                    unsigned(host_presentation::source_edge.eligible(frame))<<3;
                tail_trace::event("source-stage",frame,flags,0,now,now);
            }
            submit();
            if (log.on) log.lap(log.submit);
            log.picture();
            return true; // handled, NOT shown; the token stays with these fields
        }
    }
    // Admission belongs before acquire: vetoing an already acquired DX12 image
    // strands the swapchain. The previous async owner has drained above, and
    // capped sources still submit all compute/field work and retire their token.
    if (!begin_source_surface(g_picture,original)) {
        submit();
        if (!g_scheduled_presentation && source) native_pointer_presented(source, false);
        return true;
    }
    const auto pending = g_scheduled_presentation ? g_pending_present_source.exchange(0) : source;
    const auto token = std::uint64_t(native_pointer_source_frame(pending));
    start_present(pending, g_scheduled_presentation);
    // Publish exact ACK ownership before a terminal fence error, but don't
    // hold a swapchain image across the wait.
    g_live_submissions.admit("source-surface", frame);
    static FakeStatus fake;
    At1HalSurfaceTexture st = AT1_HAL_SURFACE_TEXTURE_INIT;
    const auto acquire_from = PresentLog::Clock::now();
    ps2::hitch::enter_present_stage("waiting for the next screen picture (at1HalSurfaceGetCurrentTexture)");
    const bool faked = fake.hit();
    if (faked && !fake.status) std::this_thread::sleep_for(std::chrono::seconds(12));
    if (faked && fake.status) st.status = static_cast<At1HalSurfaceGetCurrentTextureStatus>(fake.status);
    else {
        wt::Scope s(wt::kAcquire);
        require_live_device();
        const LiveStep step{LiveStep::acquire, "source-surface", frame, 0, g_live_submissions.size};
        at1HalSurfaceGetCurrentTexture(g_surface, &st);
    }
    ps2::hitch::enter_present_stage(nullptr);
    require_live_device(); // device loss is not a recoverable stale swapchain image
    const double acquire_ms = std::chrono::duration<double, std::milli>(PresentLog::Clock::now() - acquire_from).count();
    if (log.on) log.lap(log.acquire);
    const bool reconfigure = note_acquire(st.status, acquire_ms);
    if ((st.status != At1HalSurfaceGetCurrentTextureStatus_SuccessOptimal && st.status != At1HalSurfaceGetCurrentTextureStatus_SuccessSuboptimal) || !st.texture) {
        if (st.texture) at1HalTextureRelease(st.texture);
        submit();  // the chip still gets the work; only the screen misses this picture
        if (reconfigure) configure_surface();
        acknowledge_present(token, false);
        return true;
    }
    At1HalTextureView target = at1HalTextureCreateView(st.texture, nullptr);
    require_live_device(); // losing the device during view creation makes discard unsafe
    if (!target) {
        at1HalTextureRelease(st.texture);
        submit();
        acknowledge_present(token, false);
        return true;  // still handled by GPU; never fall back to the CPU renderer
    }
    const auto submit_from = PresentLog::Clock::now();
    ps2::hitch::enter_present_stage("submitting the picture (submit)");
    post::g_present_texture = st.texture;
    submit(target, token);
    post::g_present_texture = nullptr;
    if (log.on) log.lap(log.submit);
    if (!post::g_presented_async) {  // else the submit thread presents it and releases the texture (post)
        At1HalStatus status;
        ps2::hitch::enter_present_stage("presenting the picture (at1HalSurfacePresent)");
        {
            wt::Scope s(wt::kPresent);
            require_live_device();
            const LiveStep step{LiveStep::present, "source-surface", frame, 0, g_live_submissions.size};
            status = at1HalSurfacePresent(g_surface);
        }
        require_presented(status, "source-surface", frame);
        // Browser implicit presentation is not an established native ack point.
        acknowledge_present(token,true,g_encoded_window_receipts,g_picture.source_viewport_matches,g_picture.side_balloon,g_picture.pointer_geometry);
        if (g_present_capture.pending()) g_present_capture.complete(g_device, true);
        ps2::hitch::enter_present_stage(nullptr);
        if (log.on) log.lap(log.present);
        if (const double ms = std::chrono::duration<double, std::milli>(PresentLog::Clock::now() - submit_from).count(); ms > kSlowMs) {
            static unsigned slow = 0;
            if (slow < 20 || slow % 100 == 0) std::fprintf(stderr, "[present] submitting and presenting a picture took %.0f ms (slow %u)\n", ms, slow + 1);
            ++slow;
        }
        at1HalTextureViewRelease(target);
        at1HalTextureRelease(st.texture);
        poll_finished_present<true>();
    }
    ps2::hitch::enter_present_stage(nullptr);
    if (ps2::hitch::on()) {  // PS2_HITCH_LOG=<ms>: a picture whose hand-over took long, with the steps of it (docs/hitches.md)
        const double f = log.flush - flush0, a = log.acquire - acquire0, s = log.submit - submit0, p = log.present - present0;
        ps2::hitch::picture_times() = {f, a, s, p};
        if (f + a + s + p > ps2::hitch::threshold_ms())
            std::fprintf(stderr, "[hitch] hand-over of a picture took %.1f ms: flush %.1f, waiting for the next screen picture %.1f, submit %.1f, present %.1f\n", f + a + s + p, f, a, s, p);
        if (f + a + s + p > ps2::hitch::threshold_ms()) {
            const HitchWork *pictures[4] = {&g_hitch_now, &g_hitch_before[0], &g_hitch_before[1], &g_hitch_before[2]};
            for (int i = 0; i < 4; ++i) {
                const HitchWork &w = *pictures[i];
                std::fprintf(stderr, "[hitch]   given to the chip %d picture(s) ago: %u submits, %.2f MB of data;", i, w.submits, w.arena_bytes / 1048576.0);
                for (int k = 0; k < kPipelines; ++k)
                    if (w.commands[k]) std::fprintf(stderr, " %s %u cmds %llu groups;", kEntryPoints[k], w.commands[k], static_cast<unsigned long long>(w.groups[k]));
                std::fprintf(stderr, "\n");
            }
        }
        g_hitch_before[2] = g_hitch_before[1];
        g_hitch_before[1] = g_hitch_before[0];
        g_hitch_before[0] = g_hitch_now;
        g_hitch_now = HitchWork{};
    }
    log.picture();
    return true;
}

namespace {

// The overlay's shader: a triangle that covers the viewport (set to the panel's rectangle), each pixel read from the buffer.
constexpr const char *kOverlayShader = R"(
struct Rect { x: u32, y: u32, width: u32, height: u32 };
@group(0) @binding(0) var<storage, read> pixels: array<u32>;
@group(0) @binding(1) var<uniform> rect: Rect;
@vertex
fn vs(@builtin(vertex_index) i: u32) -> @builtin(position) vec4<f32> {
    let p = vec2<f32>(f32((i << 1u) & 2u), f32(i & 2u));
    return vec4<f32>(p * 2.0 - 1.0, 0.0, 1.0);
}
@fragment
fn fs(@builtin(position) at: vec4<f32>) -> @location(0) vec4<f32> {
    let x = min(u32(max(at.x - f32(rect.x), 0.0)), rect.width - 1u);
    let y = min(u32(max(at.y - f32(rect.y), 0.0)), rect.height - 1u);
    return unpack4x8unorm(pixels[y * rect.width + x]);
}
)";

// Optional presentation resources: a rejected allocation is not a failure
// to initialize the machine. This scope owns everything until commit.
struct OverlayAllocation {
    At1HalShaderModule module{};
    At1HalPipelineLayout pipeline_layout{};
    At1HalRenderPipeline pipeline{};
    At1HalBindGroupLayout layout{};
    At1HalBindGroup group{};
    At1HalBuffer rect{},pixels{};
    ~OverlayAllocation() {
        if (group) at1HalBindGroupRelease(group);
        if (pixels) at1HalBufferRelease(pixels);
        if (rect) at1HalBufferRelease(rect);
        if (pipeline) at1HalRenderPipelineRelease(pipeline);
        if (pipeline_layout) at1HalPipelineLayoutRelease(pipeline_layout);
        if (layout) at1HalBindGroupLayoutRelease(layout);
        if (module) at1HalShaderModuleRelease(module);
    }
};

At1HalBuffer make_optional_overlay_buffer(std::uint64_t size,At1HalBufferUsage usage) {
    auto desc=AT1_HAL_BUFFER_DESCRIPTOR_INIT;
    desc.size=size;desc.usage=usage;
    return at1HalDeviceCreateBuffer(g_device,&desc);
}

bool make_overlay_pipeline(OverlayAllocation &pending) {
    At1HalShaderModuleDescriptor md = AT1_HAL_SHADER_MODULE_DESCRIPTOR_INIT;
    md.code = view(kOverlayShader);
    pending.module = at1HalCompileShader(g_device, &md);
    if (!pending.module) return false;
    At1HalBindGroupLayoutEntry le[2] = {AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT, AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT};
    le[0].binding = 0;
    le[0].visibility = At1HalShaderStage_Fragment;
    le[0].buffer.type = At1HalBufferBindingType_ReadOnlyStorage;
    le[1].binding = 1;
    le[1].visibility = At1HalShaderStage_Fragment;
    le[1].buffer.type = At1HalBufferBindingType_Uniform;
    At1HalBindGroupLayoutDescriptor ld = AT1_HAL_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    ld.entryCount = 2;
    ld.entries = le;
    pending.layout = at1HalDeviceCreateBindGroupLayout(g_device, &ld);
    if (!pending.layout) return false;
    At1HalPipelineLayoutDescriptor pld = AT1_HAL_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    pld.bindGroupLayoutCount = 1;
    pld.bindGroupLayouts = &pending.layout;
    pending.pipeline_layout = at1HalDeviceCreatePipelineLayout(g_device, &pld);
    if (!pending.pipeline_layout) return false;
    At1HalBlendState blend = AT1_HAL_BLEND_STATE_INIT;
    blend.color.operation = At1HalBlendOperation_Add;
    blend.color.srcFactor = At1HalBlendFactor_SrcAlpha;
    blend.color.dstFactor = At1HalBlendFactor_OneMinusSrcAlpha;
    blend.alpha.operation = At1HalBlendOperation_Add;
    blend.alpha.srcFactor = At1HalBlendFactor_One;
    blend.alpha.dstFactor = At1HalBlendFactor_OneMinusSrcAlpha;
    At1HalColorTargetState color = AT1_HAL_COLOR_TARGET_STATE_INIT;
    color.format = g_surface_format;
    color.blend = &blend;
    At1HalFragmentState fragment = AT1_HAL_FRAGMENT_STATE_INIT;
    fragment.module = pending.module;
    fragment.entryPoint = view("fs");
    fragment.targetCount = 1;
    fragment.targets = &color;
    At1HalRenderPipelineDescriptor rd = AT1_HAL_RENDER_PIPELINE_DESCRIPTOR_INIT;
    rd.layout = pending.pipeline_layout;
    rd.vertex.module = pending.module;
    rd.vertex.entryPoint = view("vs");
    rd.fragment = &fragment;
    pending.pipeline = at1HalDeviceCreateRenderPipeline(g_device, &rd);
    if (!pending.pipeline) return false;
    pending.rect = make_optional_overlay_buffer(16,At1HalBufferUsage_Uniform|At1HalBufferUsage_CopyDst);
    return pending.rect != nullptr;
}

}  // namespace

void set_overlay(const std::uint32_t *rgba, std::uint32_t width, std::uint32_t height, std::uint32_t x, std::uint32_t y) {
    // Do not rewrite buffers or commit a new generation while the worker
    // owns a present for the previous overlay.
    post::drain();
    const auto hide = [] {
        if (std::exchange(g_overlay.on,false)) ++g_overlay_revision;
    };
    if (!rgba || !width || !height || !g_surface) { hide(); return; }
    const auto limit=std::min(g_video_limits.maxBufferSize,g_video_limits.maxStorageBufferBindingSize);
    const auto texels=std::uint64_t(width)*height;
    if (texels>limit/4) { hide(); return; }
    const std::uint64_t bytes=texels*4;
    const bool new_pipeline=!g_overlay.pipeline || g_overlay.format!=g_surface_format;
    if (new_pipeline || bytes>g_overlay.capacity || !g_overlay.group) {
        // WGPU can return non-null error objects. No partial transaction is
        // published until validation/OOM scopes and every handle are checked.
        OverlayAllocation pending;
        if (new_pipeline && !make_overlay_pipeline(pending)) { hide(); return; }
        const auto capacity=std::min(limit,std::max<std::uint64_t>(bytes,1u<<20));
        pending.pixels=make_optional_overlay_buffer(capacity,At1HalBufferUsage_Storage|At1HalBufferUsage_CopyDst);
        if (!pending.pixels) { hide(); return; }
        At1HalBindGroupEntry be[2] = {AT1_HAL_BIND_GROUP_ENTRY_INIT, AT1_HAL_BIND_GROUP_ENTRY_INIT};
        be[0].binding=0;be[0].buffer=pending.pixels;be[0].size=AT1_HAL_WHOLE_SIZE;
        be[1].binding=1;be[1].buffer=new_pipeline?pending.rect:g_overlay.rect;be[1].size=16;
        auto bd=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;
        bd.layout=new_pipeline?pending.layout:g_overlay.layout;bd.entryCount=2;bd.entries=be;
        pending.group=at1HalDeviceCreateBindGroup(g_device,&bd);
        if (!pending.group) { hide(); return; }
        std::swap(g_overlay.group,pending.group);
        std::swap(g_overlay.pixels,pending.pixels);
        g_overlay.capacity=capacity;
        if (new_pipeline) {
            std::swap(g_overlay.pipeline,pending.pipeline);
            std::swap(g_overlay.layout,pending.layout);
            std::swap(g_overlay.rect,pending.rect);
            g_overlay.format=g_surface_format;
        }
    }
    at1HalQueueWriteBuffer(g_queue,g_overlay.pixels,0,rgba,bytes);
    const std::uint32_t rect[4]={x,y,width,height};
    at1HalQueueWriteBuffer(g_queue,g_overlay.rect,0,rect,sizeof rect);
    g_overlay.x=x;g_overlay.y=y;g_overlay.width=width;g_overlay.height=height;
    g_overlay.on=true;
    ++g_overlay_revision;
}

void suspend_presentation() {
    g_canonical_worker_source = 0;
    post::drain(); // completion must retire its own immutable token first
    at1::window_ui::reset_presented();
    encounter::retirements={};
    g_pending_encounter_base={};
    g_picture.window.encounter_base.reset();
    g_retained_presented.store(false, std::memory_order_relaxed); // restore needs a redraw
    g_present_capture.discard(g_picture.capture_frame, "presentation suspended");
    g_picture.capture_deadline = {};
    retire_pending_picture();
    retire_delayed_sources("retire-suspend");
    motion::clear();
    hw::scene_motion_capture(false);
    g_last_native_source=0;
    g_motion_shown_successor_revision=0;
}

void reset_presentation() {
    suspend_presentation();
    g_picture = {};
    retire_scene_texture();
    g_window_pictures.reset();
    g_hud_builder.reset();
    if (g_pc_scene) hw::scene_reset();
    post::g_blit_pending = false;
}

void set_scheduled_presentation(bool enabled,void (*wake_render)()) {
    post::render_wake=enabled ? wake_render : nullptr;
    motion::render_wake=post::render_wake;
    if (g_scheduled_presentation == enabled) return;
    reset_presentation();
    g_scheduled_presentation = enabled;
    if (!enabled) g_present_capture.discard_all("presentation stopped");
}

void set_scheduled_surface_visible(bool visible) {
    static const bool fuse = [] { const char *v=std::getenv("AT1_FUSE_DX12_SOURCE"); return !v || std::strcmp(v,"0")!=0; }();
    g_scheduled_window_visible = visible;
    g_scheduled_surface_visible = fuse && visible && post::mode()==2 && std::strcmp(g_shader_backend,"dx12")==0;
    const bool capture_motion=motion::enabled();
    hw::scene_motion_capture(capture_motion);
    if (!capture_motion && (motion::recipe || g_picture.motion_deadline!=PresentationClock::time_point{})) motion::clear();
}

std::size_t pending_world_draws() { return hw::pending_world_draws(); }

bool hold_for_canonical_present() {
    if (!g_canonical_worker_source ||
        g_pending_present_source.load(std::memory_order_acquire) != g_canonical_worker_source)
        return false;
    if (post::try_idle() && !scheduled_picture_available()) {
        g_canonical_worker_source = 0;
        return false;
    }
    post::wait_idle_slice();
    return true;
}

bool pending_source_precedes(std::uint64_t next_source,bool *exact_original) {
    if (exact_original) *exact_original=false;
    if (!g_scheduled_presentation || !g_scheduled_window_visible || next_source <= 1 ||
        g_present_inflight.load(std::memory_order_acquire)) return false;
    const auto pending = native_pointer_source_frame(g_pending_present_source.load(std::memory_order_acquire));
    if (pending != next_source - 1 || g_picture.frame != pending) return false;
    const bool shown_successor = g_motion_shown_successor_revision &&
                                 g_motion_shown_successor_revision == g_picture.revision;
    if (!shown_successor && host_presentation::source_edge.eligible(next_source) &&
        !host_presentation::source_edge.original_clocked()) return false;
    const bool available=scheduled_picture_available();
    if (exact_original) *exact_original=available && pending_original_frame()==pending && clocked_original(g_picture);
    return available;
}

namespace {
const RetainedPicture &scheduled_picture() {
    return g_delayed_count ? g_delayed_sources[g_delayed_head].picture : g_picture;
}
void refresh_motion_receipt() {
    if (!motion::optional_finish.idle())
        motion::optional_finish.cancel(PresentationClock::now());
    if (!post::try_idle()) {
        const auto pending=source_ledger.enabled() ? pending_original_frame() : 0;
        if (source_ledger.includes(pending))
            source_ledger.record("gate-post-owner",pending,
                native_pointer_source_frame(g_inflight_present_source.load(std::memory_order_acquire)),
                host_presentation::source_edge.motion_deadline(pending),0,{},true);
        motion::wake_ready_queue();
        return;
    }
    if (motion::output) motion::output->expire(motion::ns(PresentationClock::now()));
    motion::publish();
    namespace hp=host_presentation;
    const auto now=PresentationClock::now();
    while (g_delayed_count) {
        const char *reason="receipt-cleared";
        std::uint64_t successor{};
        if (g_delayed_tokens[g_delayed_head].load(std::memory_order_acquire)) {
            const auto &older=g_delayed_sources[g_delayed_head].picture;
            if (older.original_timing.epoch) {
                const auto &timing=older.original_timing;
                const bool live=clocked_original(older);
                if (live && now-timing.deadline<timing.nominal_period*2) break;
                if (tail_trace::includes(older.frame))
                    std::fprintf(stderr,"[source-clock] frame=%llu phase=retire live=%u lateness_us=%lld\n",
                        (unsigned long long)older.frame,unsigned(live),
                        (long long)std::chrono::duration_cast<std::chrono::microseconds>(now-timing.deadline).count());
                retire_delayed_source(live ? "retire-clock-expired" : "retire-clock-stale");
                continue;
            }
            const auto &next=g_delayed_count>1 ?
                g_delayed_sources[(g_delayed_head+1)%g_delayed_sources.size()].picture : g_picture;
            const auto deadline=hp::source_edge.motion_deadline(next.frame);
            successor=next.frame;
            reason=deadline==PresentationClock::time_point{} ? "retire-successor-edge" : "retire-successor-due";
            bool successor_first=deadline==PresentationClock::time_point{}
                ? hp::source_edge.eligible(next.frame) : now>=deadline;
            if (!successor_first && deadline!=PresentationClock::time_point{} &&
                next.motion_deadline==deadline && motion::enabled()) {
                const auto due=std::max({now,hp::boundary.deadline(),
                    motion::held(older,now) ? older.motion_deadline : now});
                successor_first=!hp::boundary.spare_before(due,deadline);
                reason="retire-successor-cap";
            }
            if (!successor_first) break;
        }
        // The successor takes its own deadline. An old token that never
        // reached the surface is retired once, with an explicit missed ACK.
        retire_delayed_source(reason,successor);
    }
}
}
PreparedOriginal prepared_original() {
    if (!g_scheduled_presentation || !g_picture.available || !g_surface ||
        g_present_inflight.load(std::memory_order_acquire) || g_device_lost.load(std::memory_order_acquire))
        return {};
    const auto &picture = scheduled_picture();
    const auto token = pending_original_token();
    if (!token || token == g_canonical_worker_source ||
        native_pointer_source_frame(token) != picture.frame || !clocked_original(picture))
        return {};
    return {token, original_surface_deadline(picture)};
}

bool scheduled_picture_available() {
    if (!g_scheduled_presentation || !g_picture.available || !g_surface || !g_surface_width || !g_surface_height ||
        g_device_lost.load(std::memory_order_acquire)) return false;
    if (g_canonical_worker_source &&
        g_pending_present_source.load(std::memory_order_acquire) == g_canonical_worker_source &&
        !post::try_idle()) return false;
    refresh_motion_receipt();
    const auto &picture=scheduled_picture();
    const auto now=PresentationClock::now();
    const auto pending=pending_original_frame();
    if (pending==picture.frame && clocked_original(picture) && now<picture.original_timing.deadline)
        return false;
    const bool eligible=host_presentation::source_edge.eligible(picture.frame);
    const bool own_stamp=eligible && motion::held(picture,now);
    const bool pair_owns=eligible && !own_stamp && motion::owns_held_source(pending,now);
    const bool available=eligible && !own_stamp && !pair_owns;
    if (pending==picture.frame && source_ledger.includes(pending) && now>=picture.motion_deadline) {
        const char *gate=available ? "gate-ready" : !eligible ? "gate-edge" : own_stamp ? "gate-stamp" :
            motion::last_interior.binding() ? "gate-pair-shown" : "gate-pair-grid";
        source_ledger.record(gate,pending,picture.held_world_of,picture.motion_deadline,0,{},true);
    }
    if (available) motion::trace_ready_queue(motion::PreparationResult::queue_canonical,pending);
    return available;
}

bool scheduled_picture_needs_present() {
    // Skipping a repeat must not suppress the first present, an acquire retry,
    // or a distinct synthetic picture. No drain, WGPU call or clock read here.
    return g_delayed_count || !g_picture.revision || g_retained_presented.load(std::memory_order_acquire) != g_picture.revision ||
           g_presented_overlay_revision.load(std::memory_order_acquire)!=g_overlay_revision ||
           g_picture.capture_deadline != host_presentation::Clock::time_point{};
}

bool scheduled_repeat_due() {
    return g_picture.repeat_after == host_presentation::Clock::time_point{} ||
           host_presentation::Clock::now() >= g_picture.repeat_after;
}

namespace {
PictureAdmission present_retained(bool handoff_idle = false);
}
PictureAdmission present_scheduled_picture(bool allow_idle_repeat, bool redraw) {
    if (!scheduled_picture_available()) return PictureAdmission::no_work;
    if (g_present_inflight.load(std::memory_order_acquire)) return PictureAdmission::pending;
    if (redraw || scheduled_picture_needs_present()) {
        if (!redraw && g_scheduled_surface_visible && post::render_wake &&
            !g_delayed_count && !g_present_capture.armed() && !post::try_idle()) {
            const auto source = g_pending_present_source.load(std::memory_order_acquire);
            const auto now = PresentationClock::now();
            const bool due = clocked_original(g_picture) ? now >= original_surface_deadline(g_picture)
                                                        : host_presentation::boundary.ready(now);
            if (source && due && native_pointer_source_frame(source) == g_picture.frame) {
                g_canonical_worker_source = source;
                post::request_idle_wake();
                return PictureAdmission::pending;
            }
        }
        post::drain();
        g_canonical_worker_source = 0;
        // A worker can finish the source while the window is waiting for
        // ownership. Reclassify it before spending a slot on old pixels.
        if (redraw || scheduled_picture_needs_present()) return present_retained(true);
    }
    if (!allow_idle_repeat || !scheduled_repeat_due()) return PictureAdmission::no_work;
    // CPU handoff is separate from GPU completion. Do not inspect the GPU
    // tracker until the post worker has stopped using it.
    if (!post::try_idle() || g_pending_present_source.load(std::memory_order_acquire) ||
        !g_live_submissions.try_spare()) {
        // Let the host sleep on source work rather than spinning on an
        // already-due cap. Canonical attempts/redraws ignore this retry time.
        g_picture.repeat_after=host_presentation::Clock::now()+std::chrono::milliseconds(1);
        return PictureAdmission::deferred;
    }
    // The idle acquire observed the worker's release. No other render
    // producer can replace that handoff before the next submission.
    return present_retained(true);
}

bool capture_source_pending() {
    // No work, waits or clock reads in ordinary play. A selected source owns
    // its immutable display fields until its normal deadline succeeds, or the
    // bounded diagnostic hold is cancelled. The host continues polling while
    // the GS queue pauses; this is never a wait inside source ingest.
    if (!g_scheduled_presentation || !g_picture.available ||
        g_picture.capture_deadline == host_presentation::Clock::time_point{} ||
        g_device_lost.load(std::memory_order_acquire)) return false;
    post::drain(); // the worker alone may still own the capture request/buffer
    if (!g_surface || !g_surface_width || !g_surface_height)
        g_present_capture.discard(g_picture.capture_frame, "drawable unavailable");
    else if (host_presentation::Clock::now() >= g_picture.capture_deadline)
        g_present_capture.discard(g_picture.capture_frame, "presentation deadline timed out");
    if (g_present_capture.requested(g_picture.capture_frame)) return true;
    g_picture.capture_deadline = {};
    return false;
}

namespace {
void retained_blit_words(const RetainedPicture &picture,std::uint32_t (&words)[8]) {
    const auto rect=native_video::fit(int(g_surface_width),int(g_surface_height),picture.aspect);
    std::memcpy(words,picture.blit,sizeof words);
    words[5]=static_cast<std::uint32_t>(rect.width);
    words[6]=static_cast<std::uint32_t>(rect.height);
    words[7]=native_video::presentation_options(ps2::video_options(),g_render_percent!=0);
}
PictureAdmission present_retained(bool handoff_idle) {
    require_live_device();
    if (!g_surface || !g_picture.available || !g_surface_width || !g_surface_height) return PictureAdmission::no_work;
    if (g_scheduled_presentation && g_present_inflight.load(std::memory_order_acquire)) return PictureAdmission::pending;
    if (!handoff_idle) post::drain();
    if (g_scheduled_presentation && !scheduled_picture_available()) return PictureAdmission::deferred;
    const bool older=g_scheduled_presentation && g_delayed_count;
    auto &picture=older ? g_delayed_sources[g_delayed_head].picture : g_picture;
    // Admission is before acquire (a capped acquired DX12 image would be stranded).
    const bool original=g_scheduled_presentation && pending_original_frame()==picture.frame && clocked_original(picture);
    const auto source_cap=original ? original_surface_deadline(picture) : host_presentation::boundary.deadline();
    if (!begin_source_surface(picture,original)) {
        if (source_ledger.includes(picture.frame) && pending_original_frame()==picture.frame)
            source_ledger.record("gate-cap",picture.frame,picture.held_world_of,picture.motion_deadline,0,{},true);
        return PictureAdmission::deferred;
    }
    if (picture.original_timing.epoch && tail_trace::includes(picture.frame))
        std::fprintf(stderr,"[source-clock] frame=%llu phase=attempt stamp_ns=%lld cap_ns=%lld now_ns=%lld\n",
            (unsigned long long)picture.frame,(long long)motion::ns(picture.original_timing.deadline),
            (long long)motion::ns(source_cap),(long long)motion::ns(PresentationClock::now()));
    // A timer may arrive between GS packets. Pending guest recording is not
    // part of the already submitted source, even on its first scheduled present.
    g_live_submissions.admit("retained", picture.frame); // before taking a source token or surface image
    // Fields, deinterlace selection and resolved DAR belong to the source.
    // Destination dimensions and host-only postfilter follow live settings.
    if (picture.widescreen && !(picture.aspect == ::at1::camera::requested_aspect()))
        picture.source_viewport_matches = false;
    retained_blit_words(picture,post::g_blit);
    const auto pending = (older ? g_delayed_tokens[g_delayed_head] : g_pending_present_source).exchange(0);
    const auto frame = std::uint64_t(native_pointer_source_frame(pending));
    start_present(pending, true,older ? picture.revision : 0);
    source_ledger.record("retained-attempt",frame,picture.held_world_of,picture.motion_deadline,older);
    static FakeStatus fake;
    At1HalSurfaceTexture st = AT1_HAL_SURFACE_TEXTURE_INIT;
    const auto acquire_from = PresentLog::Clock::now();
    const bool faked = fake.hit();
    if (faked && !fake.status) std::this_thread::sleep_for(std::chrono::seconds(12));
    if (faked && fake.status) st.status = static_cast<At1HalSurfaceGetCurrentTextureStatus>(fake.status);
    else {
        wt::Scope s(wt::kAcquire);
        require_live_device();
        const LiveStep step{LiveStep::acquire, "retained", picture.frame, 0, g_live_submissions.size};
        at1HalSurfaceGetCurrentTexture(g_surface, &st);
    }
    require_live_device();
    const double acquire_ms = std::chrono::duration<double, std::milli>(PresentLog::Clock::now() - acquire_from).count();
    const bool reconfigure = note_acquire(st.status, acquire_ms);
    if ((st.status != At1HalSurfaceGetCurrentTextureStatus_SuccessOptimal && st.status != At1HalSurfaceGetCurrentTextureStatus_SuccessSuboptimal) || !st.texture) {
        if (st.texture) at1HalTextureRelease(st.texture);
        source_ledger.record("acquire-failed",frame,0,picture.motion_deadline,st.status);
        if (reconfigure) configure_surface();
        acknowledge_present(frame, false);
        return PictureAdmission::rejected;
    }
    At1HalTextureView target = at1HalTextureCreateView(st.texture, nullptr);
    require_live_device();
    if (!target) {
        source_ledger.record("view-failed",frame,0,picture.motion_deadline);
        at1HalTextureRelease(st.texture);
        acknowledge_present(frame, false);
        return PictureAdmission::rejected;
    }
    // The existing async job carries the exact token, words and surface handles;
    // enqueue is not completion. drain() precedes replacement/reset/next acquire.
    post::g_blit_pending = true;
    post::g_present_texture = st.texture;
    submit_retained_picture(target,frame,picture,older ? g_delayed_sources[g_delayed_head].texture.group : nullptr);
    post::g_present_texture = nullptr;
    if (post::g_presented_async) return PictureAdmission::pending;
    source_ledger.record("surface-inline",frame,0,picture.motion_deadline);
    At1HalStatus status;
    require_live_device();
    {
        const LiveStep step{LiveStep::present, "retained", picture.frame, 0, g_live_submissions.size};
        wt::Scope s(wt::kPresent);
        status = at1HalSurfacePresent(g_surface);
    }
    require_presented(status, "retained", picture.frame);
    acknowledge_present(frame,true,g_encoded_window_receipts,picture.source_viewport_matches,picture.side_balloon,picture.pointer_geometry);
    if (g_present_capture.pending()) g_present_capture.complete(g_device, true);
    at1HalTextureViewRelease(target);
    at1HalTextureRelease(st.texture);
    poll_finished_present<true>();
    return PictureAdmission::completed;
}

SceneMotionWitness &motion_witness() {
    static SceneMotionWitness witness([] {
        const auto *range=std::getenv("PS2_QA_MOTION_WITNESS");
        return range ? std::string_view(range) : std::string_view{};
    }());
    return witness;
}

enum class MotionPass { present, prepare, prequeue };
PictureAdmission present_motion(const ScheduledMotionSlot &requested,MotionPass pass=MotionPass::present) {
    const bool prepare_only=pass!=MotionPass::present;
    const bool prequeue=pass==MotionPass::prequeue;
    if (!motion::enabled() || !requested.ordinal || requested.ordinal>::at1::scene_motion::max_interior_slots ||
        requested.hz!=unsigned(host_presentation::source_edge.motion_hz()) ||
        (prepare_only && !motion::async_finish))
        return PictureAdmission::no_work;
    const auto key=motion::finish_key(requested);
    const bool exact_warm=motion::early_slot.ordinal && key==motion::finish_key(motion::early_slot);
    if (!post::try_idle()) {
        if (exact_warm) motion::wake_ready_queue();
        return PictureAdmission::no_work;
    }
    const auto pair=scheduled_motion_pair();
    const bool adaptive=pair.midpoint!=PresentationClock::time_point{};
    if (!pair || pair.before!=requested.before || pair.after!=requested.after ||
        (!adaptive && requested.deadline<=pair.before_deadline) || requested.expires>pair.after_deadline ||
        requested.expires<=requested.deadline || !motion::left.binding()) {
        if (exact_warm) motion::trace_ready_queue(motion::PreparationResult::queue_pair,pending_original_frame());
        return PictureAdmission::no_work;
    }
    auto now=PresentationClock::now();
    if (now>=requested.expires) return PictureAdmission::no_work;
    if (adaptive && (requested.ordinal!=1 || requested.deadline!=pair.midpoint || requested.expires!=pair.midpoint_expires))
        return PictureAdmission::no_work;
    namespace hp=host_presentation;
    const bool held_interval=motion::async_finish && !adaptive &&
        pair.held_deadlines[0]!=PresentationClock::time_point{};
    const auto *pending_hold=motion::held_world.find(pending_original_frame());
    if ((prequeue && !held_interval) ||
        (pass==MotionPass::prepare && (adaptive || now+hp::motion_record_lead>=requested.deadline)))
        return PictureAdmission::no_work;
    auto lead=hp::Clock::duration(adaptive ? hp::slow_motion_record_lead : hp::motion_record_lead);
    if (pass==MotionPass::prepare) lead=hp::motion_grid(requested.hz);
    const bool parallel=motion::parallel_finish_enabled(held_interval);
    const bool reserved_held=prequeue && pending_hold && requested.deadline==pending_hold->motion_deadline &&
        motion::reserve_held_source(pair,parallel);
    if (prequeue) lead=std::chrono::nanoseconds(reserved_held
        ? ::at1::wgpu_scene::reserved_held_lookahead_ns(motion::output->left(),motion::output->right(),
                                                       motion::ns(requested.deadline),requested.ordinal,requested.hz)
        : ::at1::wgpu_scene::held_record_limit_ns);
    const auto count=[&](motion::ReceiptTotals::Turn why) { motion::totals.turn(pair.after,requested.ordinal,why); };
    count(motion::ReceiptTotals::offered_turn);
    auto &cap=hp::boundary;
    const auto preview=[&](PresentationClock::time_point at) {
        return cap.preview_motion(std::max(at,requested.deadline),requested.expires,
                                  pair.after_deadline,adaptive ? 0u : requested.hz);
    };
    if (preview(now)==PresentationClock::time_point{}) {
        count(motion::ReceiptTotals::cap_blocked);
        if (exact_warm) motion::trace_ready_queue(motion::PreparationResult::queue_cap);
        return PictureAdmission::no_work;
    }
    const bool ready=exact_warm && motion::optional_finish.ready_to_submit(key);
    const bool check_credit=!prepare_only || (prequeue && ready);
    const bool spare=check_credit && g_live_submissions.try_spare(/*refresh_completion=*/true);
    ::at1::wgpu_scene::MotionSlot slot{&motion::output->right(),motion::completed(),pair.before,motion::ns(pair.shown),
        motion::ns(now),motion::ns(requested.deadline),motion::ns(requested.expires),true,requested.ordinal,
        std::chrono::duration_cast<std::chrono::nanoseconds>(lead).count(),prequeue,reserved_held,requested.hz};
    const bool sources_ready=motion::output->left().sealed.reached_by(slot.completed) &&
        motion::output->right().sealed.reached_by(slot.completed);
    const auto queue_report=[&](motion::PreparationResult result,std::uint64_t observed=0,std::uint64_t required=0) {
        if (!ready || !motion::trace_selection().count) return;
        const auto at=PresentationClock::now();
        motion::preparation_journal.add(result,pair.before,pair.after,requested.ordinal,at,
                                        requested.expires-at,{},observed,required);
    };
    if (!spare) queue_report(motion::PreparationResult::queue_credit,g_live_submissions.size,g_live_submissions.limit()-1);
    if (!sources_ready) queue_report(motion::PreparationResult::queue_source,slot.completed.index,
        std::max(motion::output->left().sealed.index,motion::output->right().sealed.index));
    const auto draw=motion::output->queued_draw(slot);
    const MotionFence tail{g_live_submissions.epoch,g_live_submissions.last};
    // Only the blit of the sole outstanding motion draw may use the
    // otherwise reserved credit. Its bank stays owned through that reader.
    const bool ordered=g_live_submissions.size==1 && draw.index && draw==tail && !draw.reached_by(slot.completed);
    if (!prepare_only && !spare && !ordered) count(motion::ReceiptTotals::queue_blocked);
    if (!prepare_only && !sources_ready) count(motion::ReceiptTotals::source_fence);
    now=PresentationClock::now();
    slot.now_ns=motion::ns(now);
    if (now>=requested.expires) return PictureAdmission::no_work;
    const auto queue_draw=[&](std::span<const At1HalCommandBuffer> batch) {
        const auto ready=PresentationClock::now();
        if (preview(ready)==PresentationClock::time_point{}) return MotionFence{};
        const auto index=g_live_submissions.submit(batch,"motion-draw",pair.after);
        motion::totals.draw_submitted+=index!=0;
        return MotionFence{g_live_submissions.epoch,index};
    };
    const bool early=!adaptive || now<requested.deadline;
    if (!motion::output->queued_draw(slot).index && motion::async_finish) {
        auto &finish=motion::optional_finish;
        if (spare && sources_ready) {
            if (auto result=finish.take(key); result) {
                queue_report(motion::PreparationResult::queue_taken);
                std::array<At1HalCommandBuffer,SceneMotionOutput::max_chunks> ordered{};
                for (unsigned i=0;i<result.count;++i) ordered[i]=result.commands[i].get();
                const auto submitted_at=PresentationClock::now();
                if (motion::output->submitted(result.target,result.receipt,queue_draw(std::span(ordered).first(result.count)))) {
                    finish.submitted();
                    queue_report(motion::PreparationResult::queue_submitted,g_live_submissions.last);
                    if (prequeue && tail_trace::includes(pair.after))
                        tail_trace::event("motion-prequeue",pair.after,requested.ordinal,motion::ns(requested.deadline),
                                          submitted_at,PresentationClock::now());
                } else queue_report(motion::PreparationResult::queue_refused);
                return PictureAdmission::deferred; // never wait on the optional draw
            }
        }
        // The exact source seals are already submitted and immutable. Record
        // and Finish on the CPU while that GPU work is running; waiting for
        // its fence here serialized both costs inside the short optional slot.
        // Bank reuse still checks its last reader. Only the guarded take above
        // may submit, retaining the mandatory source's queue credit.
        const bool record_turn=held_interval ? prequeue : early;
        if (record_turn) {
            const auto report=[&](motion::PreparationResult result,PresentationClock::time_point at,
                                  PresentationClock::duration cost={}) {
                motion::preparation_journal.add(result,pair.before,pair.after,requested.ordinal,at,requested.expires-at,cost);
            };
            if (!finish.can_prepare(key.epoch,motion::record_cost,now)) {
                if (prequeue) report(finish.idle() ? motion::PreparationResult::backoff
                                                       : motion::PreparationResult::finish_busy,now);
                return PictureAdmission::deferred;
            }
            // After an actual interior, a later warm recording must still
            // leave room for the exact intervening source that owns the FIFO.
            // Already prepared or queued draws have passed this new-work gate.
            if (held_interval && parallel && motion::last_interior.binding() && pending_hold) {
                const auto cost=finish.preparation_cost(key.epoch,motion::record_cost,now);
                const auto held_runway=pending_hold->motion_deadline-now;
                if (cost>held_runway) {
                    motion::preparation_journal.add(motion::PreparationResult::held_source_pressure,
                        pair.before,pair.after,requested.ordinal,now,held_runway,cost);
                    return PictureAdmission::deferred;
                }
            }
            const auto encoders=motion::output->can_record(slot) ? finish.start(parallel) : 0u;
            if (!encoders) {
                if (prequeue) report(motion::PreparationResult::unavailable,now);
                return PictureAdmission::deferred;
            }
            ++motion::totals.record_attempted;
            const auto begin=PresentationClock::now();
            auto recording=motion::output->prepare(slot,hw::scene_motion_renderer(),encoders);
            const auto end=PresentationClock::now();
            if (tail_trace::includes(pair.after))
                tail_trace::event("motion-record",pair.after,requested.ordinal,motion::ns(requested.expires),begin,end);
            if (end>=requested.expires) {
                ++motion::totals.record_expired;
                finish.missed_record(key.epoch,motion::record_cost,begin,end);
                if (recording) motion::output->submitted(recording.target,recording.receipt,{});
                report(motion::PreparationResult::record_expired,end,end-begin);
            } else if (recording) {
                finish.enqueue(key,motion::record_cost,begin,std::move(recording));
                report(motion::PreparationResult::record_ready,end,end-begin);
                if (prequeue) return PictureAdmission::pending;
            } else report(motion::PreparationResult::record_refused,end,end-begin);
        }
        return PictureAdmission::deferred;
    }
    if (prepare_only) return PictureAdmission::no_work;
    if ((!spare && !ordered) || !sources_ready) return PictureAdmission::deferred;
    if (spare && early && motion::output->can_record(slot)) {
        ++motion::totals.record_attempted;
        if (motion::output->record(slot,hw::scene_motion_renderer(),[&](At1HalCommandBuffer cmd) {
            return queue_draw(std::span(&cmd,1));
        }))
            return PictureAdmission::deferred;
    }
    if (preview(now)!=now) return PictureAdmission::deferred;
    auto bank=ordered ? motion::output->claim_ordered(slot,tail) : motion::output->claim(slot);
    if (!bank) {
        count(motion::ReceiptTotals::draw_fence);
        return PictureAdmission::deferred;
    }
    // No source reservation, source pointer ACK, upload or guest render work here.
    At1HalSurfaceTexture drawable=AT1_HAL_SURFACE_TEXTURE_INIT;
    at1HalSurfaceGetCurrentTexture(g_surface,&drawable);
    require_live_device();
    if (!drawable.texture || (drawable.status!=At1HalSurfaceGetCurrentTextureStatus_SuccessOptimal &&
                              drawable.status!=At1HalSurfaceGetCurrentTextureStatus_SuccessSuboptimal)) {
        if (drawable.texture) at1HalTextureRelease(drawable.texture);
        motion::output->release_claim(slot);
        return PictureAdmission::rejected;
    }
    const auto view=at1HalTextureCreateView(drawable.texture,nullptr);
    require_live_device();
    if (!view) {
        at1HalTextureRelease(drawable.texture);
        motion::output->release_claim(slot);
        return PictureAdmission::rejected;
    }
    now=PresentationClock::now();
    slot.now_ns=motion::ns(now);
    const auto pending=pending_original_frame();
    const auto *pending_middle=motion::held_world.find(pending);
    const bool middle_due=pending_middle &&
        motion::owns_held_source(pending,now);
    const auto &right=motion::right.picture;
    slot.spare=motion::held(right,now) && preview(now)==now &&
        (pending==pair.after || middle_due);
    const auto &left=motion::left.picture;
    auto *middle=motion::held_world.at(requested.deadline);
    // Retire the exact FIFO source at most once. A late grid turn cannot skip
    // an older held HUD and attest a newer overlay out of source order.
    if (middle && pending_middle && middle->frame>pending_middle->frame) middle=pending_middle;
    // A successful acquisition has to complete its swapchain lifecycle.
    // After expiry close it with the last shown original, not stale motion
    // and not an early first ACK of the held successor.
    const auto interior=motion::output->eligible(slot) &&
        motion_window_pair(left,motion::right.picture,at1::window_ui::display()) &&
        host_presentation::boundary.begin(now) ? motion::output->group(bank) : nullptr;
    const bool show_middle=middle && middle_due;
    const auto &last=motion::last_interior;
    const bool use_last=last.binding() && motion_window_aperture(left,last.picture,at1::window_ui::display());
    post::write_picture_uniform(left.blit,false);
    const auto enc=at1HalBeginEncoding(g_device,nullptr);
    WindowReceipts receipts{};
    const bool fresh=encode_motion_picture(enc,view,left,right,motion::left.binding(),interior,middle,
        show_middle ? &receipts : nullptr,use_last ? &last : nullptr);
    bool sampled=false;
    if (fresh && motion_witness().requested(pair.before,pair.after)) [[unlikely]] {
        const auto &a=motion::output->left(), &b=motion::output->right();
        if (const auto sample=motion::output->claimed_sample(slot))
            sampled=motion_witness().encode(g_device,enc,{a.target->color(),bank->color(),b.target->color()},
                g_video_limits.maxBufferSize,a.token,b.token,requested.ordinal,
                sample->offset_ns,sample->span_ns,bool((middle ? *middle : left).window.visible_hud()),
                bool(middle && middle->window.visible_hud()));
    }
    motion::output->release_claim(slot);
    const auto cmd=at1HalEncoderFinish(enc,nullptr);
    require_live_device();
    const auto index=g_live_submissions.submit(cmd,"motion-blit",pair.after);
    motion::totals.blit_submitted+=fresh && index!=0;
    if (fresh) motion::output->consumed(bank,{g_live_submissions.epoch,index});
    else if (use_last) motion::output->consumed(motion::last_interior_target,{g_live_submissions.epoch,index});
    at1HalCommandBufferRelease(cmd);
    at1HalEncoderRelease(enc);
    const auto result=at1HalSurfacePresent(g_surface);
    require_presented(result,"motion-blit",pair.after);
    // The mixed replay does not attest a scene-wide camera. Only a genuinely
    // shown interior suppresses new world picks; an expired-acquire fallback
    // actually shows the last original again and restores its exact camera.
    auto visible_ui=left.pointer_geometry;
    if (fresh) {
        if (!desktop_input::same_visible_ui(left.pointer_geometry,right.pointer_geometry) ||
            (middle && !desktop_input::same_visible_ui(left.pointer_geometry,middle->pointer_geometry))) visible_ui.reset();
    } else if (use_last) visible_ui=last.picture.pointer_geometry;
    if (left.pointer_source) desktop_input::pointer_bridge().shown_optional_scene(
        native_pointer_source_timeline(left.pointer_source),
        native_pointer_source_frame(left.pointer_source),fresh || use_last,visible_ui);
    host_presentation::completed(true,0); // host present count only, never a world source receipt
    if (sampled) motion_witness().presented(result);
    at1HalTextureViewRelease(view);
    at1HalTextureRelease(drawable.texture);
    if (fresh) {
        if (motion::early_slot.before==pair.before && motion::early_slot.after==pair.after &&
            motion::early_slot.ordinal==requested.ordinal) motion::early_slot={};
        const auto shown_ns=motion::ns(PresentationClock::now());
        g_motion_shown_successor_revision=right.revision;
        auto &latest=motion::last_interior;
        latest.picture=middle ? *middle : left;
        latest.picture.pointer_geometry=visible_ui;
        at1HalBindGroupAddRef(interior);
        latest.group.reset(interior);
        motion::last_interior_target=std::move(bank);
        if (adaptive) motion::midpoint.presented=true;
        const bool account_middle=show_middle && g_delayed_count && pending_original_frame()==middle->frame;
        ++motion::shown;
        if (account_middle) at1::window_ui::commit_presented(receipts,true);
        const motion::PresentedPose receipt{pair.before,pair.after,account_middle ? middle->frame : 0,
            motion::ns(requested.deadline),shown_ns,requested.hz,requested.ordinal};
        if (auto *journal=motion::presented_pose_journal()) journal->push(receipt);
        else if (motion::shown<=8 || motion::trace(pair.before) || (account_middle && motion::trace(middle->frame)))
            motion::write_presented_pose(receipt);
        if (account_middle)
            retire_delayed_source("retire-held-composite",pair.after); // H's HUD, without certifying its old world camera
    } else ++motion::expired_acquire;
    // Deliver exact draw/consumer completions after releasing the acquired
    // image, as on the source and retained-present paths. Leave those polls
    // outside the next acquire/deadline decision and retire no source ACK.
    poll_finished_present<true>();
    return PictureAdmission::completed;
}
} // namespace

void prepare_nominal_motion(const ScheduledMotionSlot &slot) {
    if (!slot.ordinal || !motion::async_finish || scheduled_picture_available()) return;
    namespace hp=host_presentation;
    {
        const auto pair=scheduled_motion_pair();
        if (pair && pair.before==slot.before && pair.after==slot.after &&
            pair.held_deadlines[0]!=PresentationClock::time_point{}) {
            const auto now=PresentationClock::now();
            auto &existing=motion::early_slot;
            if (existing.ordinal && now<existing.expires) {
                (void)present_motion(existing,MotionPass::prequeue);
                return;
            }
            existing={};
            const auto *pending=motion::held_world.find(pending_original_frame());
            const auto held_deadline=pending ? pending->motion_deadline : PresentationClock::time_point{};
            const auto last_due=pending ? held_deadline : pair.after_deadline;
            const auto report=[&](motion::PreparationResult result,unsigned ordinal=0,
                                  PresentationClock::duration cost={}) {
                motion::preparation_journal.add(result,pair.before,pair.after,ordinal,now,last_due-now,cost);
            };
            if (!motion::optional_finish.idle()) {
                report(motion::PreparationResult::finish_busy);
                return;
            }
            // The completed exact draw above may still use its existing
            // queue turn. Do not start new optional CPU work over an already
            // pending native world atom or a measured producer stall.
            const bool parallel=motion::parallel_finish_enabled(/*exact_held_scene=*/true);
            if (parallel) {
                if (!hp::source_edge.producer_ready_for_motion(now)) {
                    report(motion::PreparationResult::producer_pressure);
                    return;
                }
                if (hw::pending_world_draws()>=128) {
                    report(motion::PreparationResult::native_pressure);
                    return;
                }
            }
            const auto cost=motion::optional_finish.preparation_cost(g_live_submissions.epoch,motion::record_cost,now);
            if (parallel && motion::last_interior.binding() && pending && cost>held_deadline-now) {
                motion::preparation_journal.add(motion::PreparationResult::held_source_pressure,
                    pair.before,pair.after,slot.ordinal,now,held_deadline-now,cost);
                return;
            }
            const auto cost_limit=std::chrono::nanoseconds(::at1::wgpu_scene::held_record_limit_ns);
            if (cost>cost_limit) {
                report(motion::PreparationResult::cost_limit,0,cost);
                return;
            }
            const bool reserve_held=motion::reserve_held_source(pair,parallel);
            unsigned skipped=slot.ordinal-1;
            for (;;) {
                const auto candidate=hp::motion_window(slot.hz,pair.before_deadline,pair.after_deadline,
                                                       pair.shown,now,skipped,pair.held_deadlines);
                // A later slot cannot keep H's exact HUD alive when
                // nothing has shown yet in the certified pair.
                if (!candidate.ordinal || candidate.deadline>last_due) {
                    report(motion::PreparationResult::no_runway,0,cost);
                    return;
                }
                skipped=candidate.ordinal;
                const auto lead=reserve_held && candidate.deadline==held_deadline
                    ? std::chrono::nanoseconds(::at1::wgpu_scene::reserved_held_lookahead_ns(
                        motion::output->left(),motion::output->right(),motion::ns(candidate.deadline),candidate.ordinal,slot.hz))
                    : cost_limit;
                if (candidate.deadline-now>lead) {
                    if (reserve_held && candidate.deadline<held_deadline) continue;
                    report(motion::PreparationResult::no_runway,0,cost);
                    return;
                }
                const auto legal=hp::boundary.preview_motion(candidate.deadline,candidate.expires,pair.after_deadline,slot.hz);
                if (legal==PresentationClock::time_point{} || legal-now<cost) continue;
                // If the first legal interior would leave too little time
                // to record and finish H's own pose, save that worker turn
                // for exact H. An actual earlier pose is still allowed
                // when two preparations fit inside the original grid.
                if (reserve_held && candidate.deadline<held_deadline && held_deadline-legal<cost) {
                    report(motion::PreparationResult::held_slot_reserved,candidate.ordinal,cost);
                    continue;
                }
                const ScheduledMotionSlot request{pair.before,pair.after,candidate.deadline,candidate.expires,slot.hz,candidate.ordinal};
                report(motion::PreparationResult::selected,candidate.ordinal,cost);
                if (present_motion(request,MotionPass::prequeue)==PictureAdmission::pending) existing=request;
                return;
            }
        }
    }
    if (motion::optional_finish.idle()) (void)present_motion(slot,MotionPass::prepare);
}

ScheduledMotionPair scheduled_motion_pair() {
    if (!motion::enabled() || !g_surface || !g_surface_width || !g_surface_height ||
        g_device_lost.load(std::memory_order_acquire)) return {};
    if (!post::try_idle()) {
        motion::wake_ready_queue();
        return {};
    }
    if (g_present_inflight.load(std::memory_order_acquire)) return {};
    refresh_motion_receipt();
    const auto &right=motion::right.picture;
    const auto &left=motion::left.picture;
    const auto now=PresentationClock::now();
    if (!motion::output || !motion::output->paired() || !motion::held(right,now)) {
        motion::trace_ready_queue(motion::PreparationResult::queue_pair);
        return {};
    }
    const auto &a=motion::output->left(), &b=motion::output->right();
    const auto pending=pending_original_frame();
    if (g_last_native_source!=a.token || b.token!=right.frame ||
        (pending!=b.token && !motion::owns_held_source(pending,now)) ||
        host_presentation::source_edge.motion_deadline(a.token)!=left.motion_deadline ||
        left.motion_timeline.epoch!=right.motion_timeline.epoch ||
        !motion_window_pair(left,right,at1::window_ui::display())) {
        motion::trace_ready_queue(motion::PreparationResult::queue_pair,pending);
        return {};
    }
    const auto &turn=motion::midpoint;
    if (turn.after==b.token && turn.plan) {
        if (turn.presented || PresentationClock::now()>=turn.plan.expires) return {};
        return {a.token,b.token,left.motion_deadline,right.motion_deadline,g_last_native_shown,
                turn.plan.due,turn.plan.expires};
    }
    return {a.token,b.token,left.motion_deadline,right.motion_deadline,g_last_native_shown,{},{},
            motion::held_world.deadlines()};
}


PresentationClock::time_point scheduled_source_deadline() {
    refresh_motion_receipt();
    const auto &picture=scheduled_picture();
    if (pending_original_frame()==picture.frame && clocked_original(picture))
        return original_surface_deadline(picture);
    if (!motion::enabled() || !scheduled_picture_needs_present()) return {};
    const auto now=PresentationClock::now();
    if (motion::owns_held_source(pending_original_frame(),now))
        return motion::last_interior.binding() ? motion::right.picture.motion_deadline :
            picture.motion_deadline+host_presentation::motion_grid(host_presentation::source_edge.motion_hz());
    const auto deadline=host_presentation::source_edge.motion_deadline(picture.frame);
    if (deadline==picture.motion_deadline || (motion::recipe && motion::recipe->picture==picture.frame)) return deadline;
    return {};
}

bool pending_midpoint_turn() {
    // Never hold the GS queue for a planned/missing GPU receipt. An already
    // drawable midpoint gets at most one turn for this source pair, only
    // while both queue and presentation clocks have spare source capacity.
    if (motion::midpoint.yielded || (!motion::recipe && !motion::midpoint.plan)) return false;
    const auto pair=scheduled_motion_pair();
    const auto now=PresentationClock::now();
    if (pair.midpoint==PresentationClock::time_point{} || now<pair.midpoint ||
        now>=pair.midpoint_expires || now>=pair.after_deadline ||
        !host_presentation::boundary.ready(now) ||
        !host_presentation::boundary.spare_before(now,pair.after_deadline) ||
        !g_live_submissions.try_spare(/*refresh_completion=*/true)) return false;
    const ::at1::wgpu_scene::MotionSlot slot{&motion::output->right(),motion::completed(),pair.before,
        motion::ns(pair.shown),motion::ns(now),motion::ns(pair.midpoint),motion::ns(pair.midpoint_expires),true,1};
    if (!motion::output->ready(slot)) return false;
    motion::midpoint.yielded=true;
    return true;
}

PictureAdmission present_scheduled_picture(bool allow_idle_repeat,bool redraw,const ScheduledMotionSlot *slot) {
    if (!slot || redraw || scheduled_picture_available())
        return present_scheduled_picture(allow_idle_repeat,redraw);
    return present_motion(*slot);
}

void finish_motion_output() {
    motion_witness().finish(g_device);
    if (auto *journal=motion::presented_pose_journal()) journal->finish();
    motion::preparation_journal.finish();
    source_ledger.finish();
    at1HalFinishQueueTiming(g_device);
    const auto originals=g_motion_native_shown.load(std::memory_order_relaxed);
    if (originals || motion::offered || motion::admitted || motion::refused) {
        std::fprintf(stderr,"[motion-output] source=%llu admitted=%llu refused=%llu interior=%llu acquire_fallback=%llu offered=%llu no_candidate=%llu seal_refused=%llu\n",
            (unsigned long long)originals,(unsigned long long)motion::admitted,(unsigned long long)motion::refused,
            (unsigned long long)motion::shown,(unsigned long long)motion::expired_acquire,
            (unsigned long long)motion::offered,(unsigned long long)motion::no_candidate,(unsigned long long)motion::seal_refused);
        const auto &n=motion::totals;
        using T=motion::ReceiptTotals;
        const auto turn=[&](T::Turn reason) { return static_cast<unsigned long long>(n.turns[reason]); };
        std::fprintf(stderr,"[motion-output] certified=%llu paired=%llu missed_natural=%llu published_late=%llu spare_midpoints=%llu slots=%llu record_attempted=%llu record_expired=%llu draw_submitted=%llu blit_submitted=%llu cap_blocked=%llu queue_blocked=%llu source_fence=%llu draw_not_ready=%llu\n",
            (unsigned long long)n.certified,(unsigned long long)n.paired,(unsigned long long)n.missed_natural,
            (unsigned long long)n.published_late,(unsigned long long)n.spare_midpoints,turn(T::offered_turn),
            (unsigned long long)n.record_attempted,(unsigned long long)n.record_expired,(unsigned long long)n.draw_submitted,(unsigned long long)n.blit_submitted,
            turn(T::cap_blocked),turn(T::queue_blocked),turn(T::source_fence),turn(T::draw_fence));
    }
}

bool present_overlay_change() {
    // An asynchronous present can finish after the caller returns. Check
    // its exact overlay revision instead of submitting the same redraw again.
    const auto target=g_overlay_revision;
    const auto displayed=[target] {
        return g_presented_overlay_revision.load(std::memory_order_acquire)==target;
    };
    if (displayed()) return true;
    if (g_present_inflight.load(std::memory_order_acquire)) return false;
    post::drain();
    if (displayed()) return true;
    return present_retained(true)==PictureAdmission::completed && displayed();
}

bool present_again() {
    // Report completion of this invocation; acquiring a picture only admits
    // its later presentation to the worker.
    return present_retained()==PictureAdmission::completed;
}

double busy_ms() {
    if (!g_measured) return 0.0;
    return static_cast<double>(g_measured_ns) / static_cast<double>(g_measured) * static_cast<double>(g_total_passes) / 1e6;
}

bool display(const DisplaySource &src,std::vector<std::uint32_t> &rgba,std::uint32_t &width,std::uint32_t &height) {
    flush_all();
    const auto picture=hw::scene_read_color(src.native_color);
    if(!picture)throw std::logic_error("display requires a source-owned native surface");
    width=picture.width;height=picture.height;
    if(read_native_surface_pixels(picture.color,width,height,At1HalTextureAspect_All,rgba))return true;
    rgba.clear();width=height=0;return false;
}


}


