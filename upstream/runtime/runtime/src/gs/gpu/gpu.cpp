#include "rt_nearest_compat.hpp"
#include "at1_scene_provenance.hpp"
#include "at1_scene_capture.hpp"
#include "at1_scene_epoch.hpp"
#include "at1_field_camera.hpp"
#include "at1_q38_source.hpp"
#include "sprite_texture_bounds.hpp"
#include "gpu.hpp"
#include "ordered_scene_queue.hpp"
#include "ps2/at1_tail_trace.hpp"
#include "../readback_profile.hpp"
#include "hwdraw.hpp"
#include "scene_motion_output.hpp"
#include "scene_motion_witness.hpp"
#include "native_texture_versions.hpp"
#include "overlay.hpp"
#include "setup.hpp"
#include "native_shape_buffer.hpp"
#include "at1_hd_textures.hpp"
#include "at1_fmv_frame.hpp"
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
#include "../../../../engine/include/at1/wgpu_rgb24_compositor.hpp"

#include <webgpu/webgpu.h>
#include <webgpu/wgpu.h>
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
#include "hwstat.hpp"

extern const char kSourceMemoryShader[];
extern const char kBlitShader[];
extern const char kWindowUiShader[];

namespace ps2::gs {
void swizzle_tables(std::vector<std::uint32_t> &out);
}

namespace ps2::gs::gpu {
using GifWork = ps2::hitch::GifWork;
namespace rb = ::ps2::gs::readback_profile;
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
    WGPUTexture held_world_color{};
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

enum Pipeline { kUpload, kCopyRead, kCopyWrite, kLoadClut, kDisplay, kSceneDraw, kResolve, kNativeUi, kPipelines };
const char *const kEntryPoints[kPipelines] = {"upload", "copy_read", "copy_write", "load_clut", "display", "scene_draw", "resolve", "scene_canvas"};
constexpr bool native_command(Pipeline pipeline) { return pipeline==kSceneDraw || pipeline==kNativeUi; }

constexpr std::uint32_t kParamStride = 256;
constexpr std::uint32_t kClutSlots = hw::texture_import::clut_slots;
// Bound palette-heavy source submissions without shrinking the GPU slot ring.
constexpr std::uint32_t kClutSubmitLoads = 512;
// A rebound slot can be as old as the previous logical submit's first allocation.
// This bound is independent of LiveSubmissions: load/seed/import dispatches
// access the ring in queue order, including across physical encoder cuts. The
// post handoff is drained before another encoder can submit those accesses.
static_assert(2 * kClutSubmitLoads + 2 < kClutSlots);
std::uint32_t clut_submit_load_limit() {
    static const auto limit = [] {
        const auto value = os::env("AT1_CLUT_SUBMIT_LOADS_QA");
        if (value.empty()) return kClutSubmitLoads;
        std::uint32_t parsed = 0;
        const auto end = value.data() + value.size();
        const auto [next, error] = std::from_chars(value.data(), end, parsed);
        if (next != end || error != std::errc{} || parsed < 64 || parsed > kClutSubmitLoads)
            return kClutSubmitLoads;
        std::fprintf(stderr, "[gpu] qualification: max palette loads per submission=%u\n", parsed);
        return parsed;
    }();
    return limit;
}
constexpr std::uint32_t kClutEntries = 512;
constexpr std::uint32_t kPrimWords = 28;
// word 1 of a shape: its kind (0 triangle, 1 sprite, 2 line, 3 point) in the low byte, and kUpscaledSource when its texture is an
// upscaled picture the GS drew (source_memory.wgsl reads both)
constexpr std::uint32_t kKindMask = 0xFFu, kUpscaledSource = 0x100u, kExactRtNearest = 0x200u;
constexpr std::uint32_t kSetupWords = 40;  // 25 fields, then the texture, frame and depth formats as the shader needs them (fmt_words)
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
void on_device_lost(WGPUDevice const *, WGPUDeviceLostReason reason, WGPUStringView message, void *, void *) {
    if (reason == WGPUDeviceLostReason_CallbackCancelled || reason == WGPUDeviceLostReason_FailedCreation) return;
    g_device_lost.store(true, std::memory_order_release);
    const auto length = message.data ? (message.length == WGPU_STRLEN ? std::strlen(message.data) : message.length) : 0;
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

void require_presented(WGPUStatus status, const char *route, std::uint64_t frame) {
    require_live_device();
    if (status == WGPUStatus_Success) return;
    // wgpu-native 29.0.1.1 returns Error without calling the device-loss
    // callback. It then treats a released image as unpresented and its discard
    // can abort across the C ABI on a lost device. This is not an acquisition
    // Timeout/Outdated: there is no usable image-lifetime result on this API.
    ::ps2::terminal_log::report("[gpu] terminal surface present failure: route=%s frame=%llu status=%u; refusing further native GPU work\n",
        route, static_cast<unsigned long long>(frame), static_cast<unsigned>(status));
    exit_failed_presentation();
}

WGPUInstance g_instance = nullptr;
WGPUAdapter g_adapter = nullptr;
WGPUSurface g_surface = nullptr;
present_capture::Capture g_present_capture; // same owner/handoff as the active swap-chain image
SurfaceTarget g_surface_target{};
WGPUTextureFormat g_surface_format = WGPUTextureFormat_Undefined;
WGPUPresentMode g_present_mode = WGPUPresentMode_Fifo;
int g_boot_present_request = 0;
std::uint32_t g_frame_latency = 0;  // pictures the swap chain may keep in flight; 0 = the library's default (2)
std::uint32_t g_surface_width = 0, g_surface_height = 0;
WGPURenderPipeline g_blit = nullptr;
WGPUBindGroup g_blit_group = nullptr;
WGPUBuffer g_blit_params = nullptr;
constexpr std::uint32_t kBlitScene = 0x40000000u; // previous is the row pitch, not another field
constexpr std::uint32_t kBlitTexture = 0x20000000u;
bool g_pc_scene = false;
WGPUBindGroupLayout g_blit_layout = nullptr;
WGPUBindGroup g_scene_group = nullptr;
WGPUTexture g_blit_dummy = nullptr;
WGPUTextureView g_blit_dummy_view = nullptr;
struct RetainedSceneTexture {
    hw::SceneTexture texture;
    WGPUBindGroup group{};
} g_scene_texture;
struct DelayedSource {
    RetainedPicture picture;
    RetainedSceneTexture texture;
};
std::array<DelayedSource,delayed_source_capacity> g_delayed_sources;
std::size_t g_delayed_head{}, g_delayed_count{};
void retire_scene_texture() {
    if (g_scene_texture.group) wgpuBindGroupRelease(g_scene_texture.group);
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
    if (front.texture.group) wgpuBindGroupRelease(front.texture.group);
    front={};
    g_delayed_head=(g_delayed_head+1)%g_delayed_sources.size();
    --g_delayed_count;
}
void retain_delayed_source() {
    if (g_delayed_count==g_delayed_sources.size()) retire_delayed_source("retire-overflow",g_picture.frame);
    const auto slot=(g_delayed_head+g_delayed_count)%g_delayed_sources.size();
    auto &next=g_delayed_sources[slot];
    next={g_picture,g_scene_texture};
    wgpuBindGroupAddRef(next.texture.group);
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
std::uint64_t pending_original_frame() {
    const auto &pending=g_delayed_count ? g_delayed_tokens[g_delayed_head] : g_pending_present_source;
    return native_pointer_source_frame(pending.load(std::memory_order_acquire));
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
WGPUBuffer g_scene_pixels = nullptr;
std::uint64_t g_scene_capacity = 0;
// The overlay (overlay.hpp): the quick menu's panel, drawn over the game's picture in the present pass with alpha blending. Its pixels
// sit in a storage buffer like everything else here (no texture: the same code on every native backend).
struct Overlay {
    WGPURenderPipeline pipeline = nullptr;
    WGPUTextureFormat format = WGPUTextureFormat_Undefined;
    WGPUBindGroupLayout layout = nullptr;
    WGPUBindGroup group = nullptr;
    WGPUBuffer pixels = nullptr, rect = nullptr;
    std::uint64_t capacity = 0;  // bytes of `pixels`
    std::uint32_t x = 0, y = 0, width = 0, height = 0;
    bool on = false;
} g_overlay;
struct WindowLayer {
    at1::window_ui::Packet packet;
    // Presentation tickets belong to a source frame; unchanged GPU data does not.
    struct Payload {
        WGPUBindGroup group=nullptr;
        WGPUBuffer surface=nullptr,draws=nullptr,atlas=nullptr;
        std::size_t draw_capacity{},atlas_capacity{};
        ~Payload() {
            if(group)wgpuBindGroupRelease(group);
            if(surface)wgpuBufferRelease(surface);
            if(draws)wgpuBufferRelease(draws);
            if(atlas)wgpuBufferRelease(atlas);
        }
    };
    std::shared_ptr<const Payload> gpu;
};
at1::window_ui::Pictures<WindowLayer> g_window_pictures;
WGPURenderPipeline g_window_pipeline=nullptr;
WGPUTextureFormat g_window_format=WGPUTextureFormat_Undefined;
WGPUBindGroupLayout g_window_layout=nullptr;
WindowReceipts encode_window_ui(WGPURenderPassEncoder pass,const WindowPicture &window,
                                at1::window_ui::FittedViewport fitted,bool canonical);
WindowReceipts g_encoded_window_receipts{}; // sync completion only; async copies into its job
std::uint32_t g_field = 0, g_last_width = 0, g_last_height = 0;
bool g_have_previous = false;
std::uint32_t g_scale = 1, g_copy_words = 1u << 20, g_field_words = 1u << 19;
int g_render_percent = 0; // nonzero only for output-driven primary startup with a drawable
std::uint32_t g_sharp_2d = 1;

std::uint32_t field_base(std::uint32_t field) { return g_copy_words + (field & 1u) * g_field_words; }

bool g_timestamps = false;
bool g_discrete_adapter = false;
std::uint32_t g_vendor_id = 0;  // PCI vendor id of the chosen adapter (0x8086 Intel), 0 when unknown
WGPUQuerySet g_queries = nullptr;
WGPUBuffer g_query_resolve = nullptr, g_query_read = nullptr;
bool g_query_pending = false, g_query_ready = false;
std::uint64_t g_measured_ns = 0, g_measured = 0, g_total_passes = 0;
WGPUDevice g_device = nullptr;
WGPULimits g_video_limits = WGPU_LIMITS_INIT;
WGPUQueue g_queue = nullptr;
WGPUBuffer g_vram = nullptr, g_tables = nullptr, g_params = nullptr, g_data = nullptr, g_clut = nullptr, g_scratch = nullptr, g_readback = nullptr;
bool g_rendered[512] = {};

// CT24 host uploads replace RGB at every raster sample but preserve the high
// byte. Keep g_rendered for CT32/T8H/T4H consumers; this independent certificate
// is usable only by the native scene's bounded direct-color sprite admission.
struct SceneRgbUploads {
    std::array<std::uint32_t,512> blocks{}; // 32 physical 256-byte blocks per page
    std::array<std::uint32_t,512> rgba{}; // CT32 additionally requires a uniform high byte
    void reset() { blocks.fill(0); rgba.fill(0); }
    void uploaded_block(std::uint32_t block, bool whole_word) {
        if (block < blocks.size()*32u) {
            blocks[block>>5] |= 1u<<(block&31u);
            if (whole_word) rgba[block>>5] |= 1u<<(block&31u);
        }
    }
    void invalidate(std::uint64_t lo, std::uint64_t hi) {
        if (hi<=lo) return;
        const auto first=lo>>13, last=(hi-1)>>13;
        if (last-first>=512) { reset(); return; }
        for (auto page=first; page<=last; ++page) blocks[page&511u]=rgba[page&511u]=0;
    }
    bool covers(std::uint64_t lo, std::uint64_t hi, bool whole_word=false) const {
        if (hi<=lo || hi>kMemorySize) return false;
        const auto &proof=whole_word ? rgba : blocks;
        const auto first=lo>>8, last=(hi-1)>>8;
        for (auto page=first>>5; page<=last>>5; ++page) {
            auto mask=~0u;
            if (page==first>>5) mask&=~0u<<(first&31u);
            if (page==last>>5) mask&=~0u>>(31u-(last&31u));
            if ((proof[page]&mask)!=mask) return false;
        }
        return true;
    }
} g_scene_rgb_uploads;
std::uint64_t g_params_size = 0, g_data_size = 0;
WGPUBindGroupLayout g_layout = nullptr;
WGPUPipelineLayout g_pipeline_layout = nullptr;
WGPUBindGroup g_group = nullptr;
WGPUComputePipeline g_pipelines[kPipelines] = {};
WGPUComputePipeline g_native_clut_pipeline = nullptr;
struct Command {
    Pipeline pipeline;
    std::uint32_t x, y;
    std::uint32_t param;
    bool mip = false;  // source mip metadata is consumed by the native material owner
    bool covered_clut = false; // keep the command index for native interleaving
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
enum Why { kWhyKey, kWhyTexel, kWhyUnder, kWhyOverlap, kWhyZ, kWhyUpload, kWhyClut, kWhyCopy, kWhySize, kWhyFlush,
kWhys };
const char *const kWhyName[kWhys] = {"buffers", "texel", "drawn-under", "overlap", "depth", "upload", "palette", "copy", "size", "other"
};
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
inline void write(WGPUQueue queue, WGPUBuffer buffer, std::uint64_t offset, const void *data, std::size_t size) {
    Scope s(kWrite);
    if (g_on) g_bytes += size;
    ordered_scene_queue::write_buffer(queue, buffer, offset, data, size);
}
}  // namespace wt

std::vector<Command> g_commands;
std::vector<std::array<std::uint32_t, kParamStride / 4>> g_param_records;
struct Arena {
    struct TitlePayload { std::uint64_t offset, bytes; unsigned id; };
    std::vector<TitlePayload> title_payloads;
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
    void clear() { used = 0; title_payloads.clear(); }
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
    unsigned title_id{};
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
    WGPUBuffer buffer=nullptr;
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
                       std::uint64_t generation,std::uint64_t serial,unsigned title_id=0,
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
                if(initialized(e))transfers.push_back({at,e.offset,bytes,false,title_id});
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
                    if(initialized(shared))transfers.push_back({at,shared.offset,bytes,false,title_id});
                    return;
                }
            }
        }
        if(bytes>capacity-used) {rollover=true;return;}
        // Never publish a cache entry unless its cold copy is also scheduled.
        if(transfers.size()==transfers.capacity())
            transfers.reserve(std::max<std::size_t>(16,transfers.capacity()*2));
        entries.insert_or_assign(key,Entry{image,owner,payload.data(),payload.size(),generation,serial,used,transfers.size()});
        transfers.push_back({at,used,bytes,true,title_id});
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
               std::uint64_t generation,std::uint64_t serial,unsigned title_id=0) try {
        if(image)admit_payload(arena_word,image,{image->blocks.data(),image->blocks.size()},
                              "image:"+image->key,generation,serial,title_id,image);
    } catch(const std::bad_alloc &) {}
    template<class T> void admit_immutable(std::uint32_t arena_word,const std::shared_ptr<const T> &owner,
                                          std::span<const std::uint32_t> payload,std::uint64_t serial) try {
        // An address is only a lookup hint. The weak owner, retained data
        // range and submit generation above must still match on every hit.
        if(owner)admit_payload(arena_word,owner,payload,
            "owned:"+std::to_string(reinterpret_cast<std::uintptr_t>(owner.get())),0,serial);
    } catch(const std::bad_alloc &) {}
} g_texture_resident;

// Private whole-image material: content ownership is unrelated to guest
// pointers, VRAM page stamps, DDS lookup, and playhead/tint/opacity changes.
struct TitleIoCounters {
    std::atomic<std::uint64_t> host{}, fills{}, reads{};
};
// Five retail images fit comfortably; bound diagnostic cardinality even
// if a debugger or savestate keeps modifying the authenticated buffers.
std::array<TitleIoCounters, 18> g_title_io;
struct TitleBackdrop {
    struct Entry {
        std::vector<std::uint8_t> rgb;
        std::shared_ptr<const at1::hd::Image> image;
    };
    std::array<Entry, 8> cache;
    unsigned next{}, cursor{}, count{};
    std::uint64_t version{}, backdrop_version{};
    std::uint64_t tex0{};
    std::uint32_t x{}, y{};
    std::array<std::uint32_t, 2> rgba{};
    std::array<std::shared_ptr<const at1::hd::Image>, 2> images;
    std::shared_ptr<const at1::hd::Image> batch;
    const State *batch_state{}; // valid only inside synchronous emit_title/flush_batch
    const Vertex *batch_vertices{};
    hw::TitleLayer batch_layer{};
    std::uint32_t batch_material = hw::kOwnedRgba;
    bool title_lease = false; // excludes the generic strip producer, which uses the same material path
    std::uint64_t payload_serial{};
    std::vector<std::pair<std::shared_ptr<const at1::hd::Image>, std::uint32_t>> payloads;
    std::atomic<std::uint64_t> one{}, two{}, direct{}, layers{}, hit{}, miss{};

    std::shared_ptr<const at1::hd::Image> image(std::span<const std::uint8_t> rgb, bool draw_only) {
        using namespace at1_title_backdrop;
        if (rgb.size() != rgb_bytes) return {};
        for (const auto &e : cache)
            if (e.rgb.size() == rgb.size() && e.image->key.starts_with("at1-title/") != draw_only &&
                std::memcmp(e.rgb.data(), rgb.data(), rgb.size()) == 0) {
                if (!draw_only) hit.fetch_add(1, std::memory_order_relaxed);
                return e.image;
            }
        auto im = std::make_shared<at1::hd::Image>();
        im->key = draw_only ? "at1-backdrop/" + std::to_string(++backdrop_version) : "at1-title/" + std::to_string(++version);
        im->width = width; im->height = height; im->format = 4;
        std::vector<std::uint32_t> blocks(width * height);
        for (unsigned y = 0; y < height; ++y) for (unsigned x = 0; x < width; ++x) {
            const auto i = rgb_offset(x,y);
            blocks[y*width+x] = rgb[i] | (std::uint32_t(rgb[i+1]) << 8) | (std::uint32_t(rgb[i+2]) << 16);
        }
        im->blocks = std::move(blocks);
        cache[next] = {std::vector<std::uint8_t>(rgb.begin(), rgb.end()), im};
        next = (next + 1) % cache.size();
        if (!draw_only) miss.fetch_add(1, std::memory_order_relaxed);
        return im;
    }
} g_title_backdrop;

std::uint32_t title_material(std::uint64_t serial) {
    auto &title = g_title_backdrop;
    const auto &image = title.batch;
    const bool is_title = image->key.starts_with("at1-title/");
    if (title.payload_serial != serial) { title.payloads.clear(); title.payload_serial = serial; }
    const auto found = std::find_if(title.payloads.begin(), title.payloads.end(), [&](const auto &p) { return p.first == image; });
    std::uint32_t at;
    if (found != title.payloads.end()) at = found->second;
    else {
        at = static_cast<std::uint32_t>(g_arena.size());
        const auto bytes = image->blocks.size() * 4;
        const auto id = is_title ? static_cast<unsigned>(std::min<unsigned long>(17, std::strtoul(image->key.c_str() + 10, nullptr, 10))) : 0u;
        std::memcpy(g_arena.grow(image->blocks.size()), image->blocks.data(), bytes);
        title.payloads.emplace_back(image, at);
        if (id) g_arena.title_payloads.push_back({std::uint64_t(at)*4, bytes, id});
        g_texture_resident.admit(at, image, 0, serial, id);
    }
    if (is_title) title.layers.fetch_add(1, std::memory_order_relaxed);
    const std::uint32_t table[] = {at, image->width, image->height, 0, 0, image->width, image->height, title.batch_material};
    const auto offset = static_cast<std::uint32_t>(g_arena.size());
    std::memcpy(g_arena.grow(std::size(table)), table, sizeof table);
    return offset;
}

template<class Write>
void upload_arena(Arena &arena,std::span<const ResidentTransfer> transfers,Write write) {
    const auto write_part = [&](std::uint64_t offset,std::uint64_t bytes) {
        write(offset,arena.data()+offset/4,bytes);
        for(const auto &p:arena.title_payloads)
            if(p.offset>=offset && p.offset+p.bytes<=offset+bytes)
                g_title_io[p.id].host.fetch_add(1,std::memory_order_relaxed);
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
std::uint64_t encode_resident_textures(WGPUCommandEncoder enc) {
    std::uint64_t hits=0,cold=0,skipped=0;
    for(const auto &copy:g_texture_resident.transfers) {
        if(copy.warming) {
            wgpuCommandEncoderCopyBufferToBuffer(enc,g_data,copy.arena,g_texture_resident.buffer,copy.resident,copy.bytes);
            if(copy.title_id)g_title_io[copy.title_id].fills.fetch_add(1,std::memory_order_relaxed);
            ++cold;
        } else {
            wgpuCommandEncoderCopyBufferToBuffer(enc,g_texture_resident.buffer,copy.resident,g_data,copy.arena,copy.bytes);
            if(copy.title_id)g_title_io[copy.title_id].reads.fetch_add(1,std::memory_order_relaxed);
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
std::uint32_t g_clut_slot = 0, g_clut_cursor = 0, g_clut_loads = 0, g_texflushes = 0;
std::uint32_t g_setup_serials = 0;  // numbers the rebuilds of g_setup_cache

struct Image {
    bool active = false;
    bool rgb_uninterrupted = true;
    bool authored_scratch = false;
    std::uint32_t dbp = 0, dbw = 0, dpsm = 0, dsax = 0, dsay = 0, rrw = 0, total = 0, done = 0, bpp = 32, lead_bits = 0, id = 0;
    std::vector<std::uint8_t> pending;
} g_image;
std::uint32_t g_image_ids = 0;

struct Range {
    std::uint64_t lo = ~0ull, hi = 0;
    bool overlaps(std::uint64_t a, std::uint64_t b) const { return lo < b && a < hi; }
    void add(std::uint64_t a, std::uint64_t b) {
        lo = std::min(lo, a);
        hi = std::max(hi, b);
    }
};

// Transfer and texture addresses wrap in the same 4 MiB VRAM. Range also
// describes non-VRAM arenas, so keep its ordinary interval predicate intact.
bool vram_overlaps(const Range &a, const Range &b) {
    if (a.hi<=a.lo || b.hi<=b.lo) return false;
    const auto na=a.hi-a.lo, nb=b.hi-b.lo;
    if (na>=kMemorySize || nb>=kMemorySize) return true;
    constexpr auto mask=std::uint64_t(kMemorySize-1);
    return ((b.lo-a.lo)&mask)<na || ((a.lo-b.lo)&mask)<nb;
}

// One authenticated movie generation per physical bank. The guest can scan
// the previous bank while the next complete kick writes the other bank.
struct FmvPicture {
    std::shared_ptr<const at1::hd::Image> image;
    Range color;
    std::uint32_t bp = 0, psm = 0;
    bool linear = false;
    std::uint64_t after_wide_seal = 0; // exact still-owned source at this certified movie kick
};
constexpr std::uint32_t kFmvBankB=(at1_fmv::height/32)*(at1_fmv::width/64)*32;
std::array<FmvPicture,2> g_fmv_banks;
FmvPicture *fmv_bank(std::uint32_t bp) {
    return bp==0 ? &g_fmv_banks[0] : bp==kFmvBankB ? &g_fmv_banks[1] : nullptr;
}
struct FmvRaster {
    std::shared_ptr<const at1::hd::Image> image;
    WGPUBuffer target = nullptr;
    std::uint32_t width = 0, height = 0, pitch = 0;
    bool linear = false;
    bool operator==(const FmvRaster &) const = default;
};
FmvRaster g_fmv_raster;
struct FmvSeal {
    WGPUBindGroup group = nullptr;
    FmvRaster raster;
} g_fmv_seal;
void fmv_scene_encode(WGPUCommandEncoder enc);

// A seal is a content generation, not a native attachment's reusable ID.
// Only this one source can own the current resolved pixels. A physical
// write retires this proof even when hwdraw correctly mirrors that write.
struct RasterSeal {
    std::uint64_t frame = 0;
    WGPUBuffer pixels = nullptr;
    Range color;
    std::uint32_t bp = 0, psm = 0, surface_w = 0, surface_h = 0;
    int render_percent = 0;
    native_video::Rect fitted{};
    native_video::SceneExtent raster{};
    bool wide = false;
    bool classic_raster = false;
    // A content generation can survive several scanout tokens before a bank
    // flip. Keep its original frame for the certified movie's ownership link,
    // and track token continuity separately while its exact RGB stays intact.
    std::uint64_t last_source_frame = 0;
    std::uint64_t texture_generation = 0;
    ::at1::camera::AspectRatio aspect = ::at1::camera::classic_aspect;
} g_raster_seal;

void fmv_written(const Range &r) {
    // GS VRAM wraps at 4 MiB. Refuse a potentially wrapped write rather
    // than trusting a linear non-overlap with the certified physical bank.
    if (r.hi<=r.lo) return;
    if (g_raster_seal.frame && (r.hi>kMemorySize || g_raster_seal.color.overlaps(r.lo,r.hi)))
        g_raster_seal = {};
    for (auto &bank:g_fmv_banks)
        if (bank.image && (r.hi>kMemorySize || bank.color.overlaps(r.lo,r.hi))) bank = {};
}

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
static const char *g_shader_backend = "webgpu";

// The submit thread can stage source data, finish the encoder, submit, and
// present while the render owner begins the next frame. The handoff carries
// the GPU arena, parameter records, and the surface texture to present.
// Exactness: the queue sees the same operations in the same order. Only one hand-over is in flight, and every other queue or surface
// operation (a buffer write, a read-back, the next acquire, a resize) waits for it first (drain()), so nothing can slip in between.
// PS2_GPU_SUBMIT_THREAD=1 turns it on (see platform defaults in mode()).
// Diagnostics that time the owning thread still use synchronous submission.
namespace post {
struct Job {
    WGPUCommandEncoder enc = nullptr;
    WGPUCommandBuffer finished_suffix{}; // exact final submit; never an early prefix
    bool finish_prefix_only{};
    bool admit_final_credit{}; // the last prefix already spent the prior credit
    WGPUCommandBuffer finished_prefix{};
    std::chrono::steady_clock::duration prefix_finish_wall{};
    WGPUTexture texture = nullptr;  // present this surface texture after the submit (with its view)
    WGPUTextureView view = nullptr;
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
    rb::Token readback_profile;  // diagnostic identity only; no guest/scheduling state
    WGPUBuffer data = nullptr, params = nullptr;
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
WGPUTexture g_present_texture = nullptr;  // present() sets it around submit(view): the texture the job presents and releases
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
    at1::hd::TextureRect rect;
    Range indices, palette;
    at1::hd::Consumer::FringeShadowObservation shadow;
    hw::FringePosition position;
};
std::optional<FringeProof> g_fringe_at_tag;
struct Batch {
    Shapes &prims = g_shapes;
    struct SceneOnlySprite {
        std::uint32_t before;
        std::array<std::uint32_t,kPrimWords> shape;
    };
    std::vector<SceneOnlySprite> scene_only;
    bool across_clut = false;
    std::vector<std::uint32_t> setups;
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
    int minx = 1 << 30, miny = 1 << 30, maxx = -1, maxy = -1;
    std::uint32_t fbp = 0, fbw = 0, fpsm = 0, zbp = 0, zpsm = 0;
    bool zte = false, zwrite = false;
    std::uint32_t texflushes = 0;
    int rx0 = 0, ry0 = 0, rx1 = -2, ry1 = -2;
    Range fb_range, z_range;
} g_batch;

struct SetupCache {
    std::uint32_t generation = ~0u, clut = ~0u, serial = 0;
    std::uint64_t attr = ~0ull;
    std::uint32_t setup[kSetupWords] = {};
    std::uint32_t mip[kMipWords] = {};
    std::uint32_t mip_top = 0;  // the highest mip level a pixel of this setup can read (make_mip); 0: only the base texture
    std::uint32_t flags = 0;
    std::uint64_t key = 0;
    Range tex;
} g_setup_cache;

struct PreOp {
    bool clut = false;
    bool rect_unaliased = false;  // upload: coordinates/page pitch/4 MiB wrapping do not alias disjoint rectangles
    bool authored_scratch = false;
    std::uint32_t rec[12] = {};
    Range range;
    std::uint32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0, image = 0;
};

bool uploads_overlap(const PreOp &a, const PreOp &b) {
    // The rectangle shortcut (including chunks of one IMAGE) is valid only
    // without physical/coordinate wrapping or x spilling past the page pitch.
    // Otherwise keep dispatch order even when the unwrapped byte ranges differ.
    if (!a.rect_unaliased || !b.rect_unaliased) return true;
    if (a.image && a.image == b.image) return false;
    if (!a.range.overlaps(b.range.lo, b.range.hi)) return false;
    if (a.rec[0] != b.rec[0] || a.rec[1] != b.rec[1] || a.rec[2] != b.rec[2]) return true;
    return a.x0 <= b.x1 && b.x0 <= a.x1 && a.y0 <= b.y1 && b.y0 <= a.y1;
}

// A broad-phase for a homogeneous, unaliased upload run. Disjoint 16x16
// coordinate cells prove uploads_overlap false for the same base/pitch/format;
// a shared cell is NOT a conflict proof and still takes the exact predicate.
// Fixed 2 KiB scratch, no allocations or state retained across emit_pre groups.
struct UploadCoverage {
    std::array<std::uint64_t, 256> cells;
    void clear() { cells.fill(0); }
    bool add(const PreOp &op) {
        const std::uint32_t first = op.x0 / 16, last = op.x1 / 16;
        bool separate = true;
        for (std::uint32_t word = first / 64; word <= last / 64; ++word) {
            std::uint64_t mask = ~std::uint64_t{0};
            if (word == first / 64) mask &= mask << (first % 64);
            if (word == last / 64) mask &= ~std::uint64_t{0} >> (63 - last % 64);
            for (std::uint32_t row = op.y0 / 16; row <= op.y1 / 16; ++row) {
                auto &used = cells[row * 2 + word];
                separate = separate && !(used & mask);
                used |= mask;
            }
        }
        return separate;
    }
};

// Uploads and CLUT loads run before the pending primitive batch unless they touch memory it reads or writes.
std::vector<PreOp> g_pre;
// Every PreOp is queued by queue_pre() and the queue is drained by emit_pre().
// A slot-only CLUT queue has no canonical memory writes.
bool g_pre_has_upload = false;
std::vector<Range> g_batch_reads;

// The words of graphics memory that the sprites of the open batch write, one bit per 32-bit word. The page and box tests that cut a batch
// before a shape that reads what the batch draws are all that most shapes need, but a sprite that reads memory in another layout than the frame (Metal
// Gear Solid 3 expands 8-bit indices in place into 32-bit pixels, 7,168 sprites of 16 pixels per frame) touches the same pages as the sprites before it
// and almost never the same words. The set is built when the first such sprite asks (from every shape of the batch, which must all be small sprites)
// and then grows with each sprite that joins; state 2 means a shape the set cannot hold is in the batch, and then the old tests decide alone.
struct Exact {
    std::vector<std::uint64_t> written;
    std::vector<std::uint32_t> dirty;  // the parts of `written` that are not zero, so a reset does not clear 128 KB
    int state = 0;                     // 0 not built, 1 holds every shape of the batch, 2 cannot
    Range reads;                       // state 1: the range of bytes that the reads of the region-repeat sprites of the batch span (what their snapshot has to cover)
    bool reads_ok = true;              // false when one of those sprites cannot be listed: the snapshot then takes the whole texture
    Range pending;                     // the reads of the sprite exact_clear just allowed, until exact_follow has seen it appended
    bool pending_valid = false;
    std::uint32_t tests = 0, merged = 0, hazards = 0, refused = 0;  // PS2_BATCH_LOG: sprites asked, joined, kept out by a real overlap, kept out because no exact set could be made
    std::uint64_t ns[2] = {};                                         // PS2_BATCH_LOG: processor time spent asking (exact_clear) and following (exact_follow)
} g_exact;

// Adds the time of its scope to g_exact.ns[which] when PS2_BATCH_LOG is on.
struct ExactTimer {
    bool on;
    int which;
    std::chrono::steady_clock::time_point start;
    explicit ExactTimer(int w);
    ~ExactTimer();
};
std::vector<std::uint32_t> g_swizzle;  // the processor's copy of the shader's address tables (swizzle_tables)

ExactTimer::ExactTimer(int w) : on(g_batch_log), which(w), start(g_batch_log ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{}) {}
ExactTimer::~ExactTimer() {
    if (on) {
        const auto d = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count());
        g_exact.ns[which] += d;
    }
}

void exact_reset() {
    for (const std::uint32_t i : g_exact.dirty) g_exact.written[i] = 0;
    g_exact.dirty.clear();
    g_exact.state = 0;
    g_exact.reads = Range{};
    g_exact.reads_ok = true;
    g_exact.pending_valid = false;
}

// The shader's addr() (source_memory.wgsl) for the format words `f` of a setup (fmt_words): the word of graphics memory that texel or pixel (x, y) lives in.
std::uint32_t word_at(const std::uint32_t *f, std::uint32_t x, std::uint32_t y) {
    const std::uint32_t pws = f[3] & 15u, phs = (f[3] >> 4) & 15u, nbit = (f[3] >> 10) & 1u;
    const std::uint32_t n = g_swizzle[f[2] + ((y & ((1u << phs) - 1u)) << pws) + (x & ((1u << pws) - 1u))];
    const std::uint32_t a = f[0] + ((x >> pws) + (y >> phs) * f[1]) * 8192u + (n >> nbit);
    return (a & 0x3FFFFFu) >> 2;
}

constexpr std::uint32_t kExactPixels = 1024;  // the largest sprite whose pixels are listed word by word, and the most texels one sprite is asked about

// The whole texel coordinates (before the wrap mode, `lo` to `hi` on each axis) that the pixels of a sprite can read, worked out the way the draw program does it
// (shade_at, sample in source_memory.wgsl): a pixel's position is x + j / SCALE (upscaled, moved back by (1 - 1 / SCALE) / 2), the texture coordinate is linear in it, a nearest read takes floor(u) and a bilinear one the
// four texels from floor(u - 0.5) on. A texel more on each side only where the 32-bit float arithmetic of the draw program may not give exactly the number worked out here: in
// the plain case (texture coordinates in 12.4 fixed point, a sprite whose width in pixels is a power of two) every step is exact and a coordinate that lies on a texel edge
// (the usual half-texel offset of a bilinear sprite) is not widened, so the sprite does not touch the row above it.
bool sprite_taps(const std::uint32_t *rec, const std::uint32_t *setup, int minx, int miny, int maxx, int maxy, int lo[2], int hi[2]) {
    if ((rec[1] & kKindMask) != 1 || !(setup[0] & 2u)) return false;
    const bool fst = setup[0] & 16u, bilinear = setup[0] & 16384u;
    float f[4], uv[6];
    std::memcpy(f, rec + 4, sizeof f);
    std::memcpy(uv, rec + 15, sizeof uv);
    const double samples = static_cast<double>(g_scale);
    for (int axis = 0; axis < 2; ++axis) {
        const double origin = f[axis], d = f[2 + axis], a = uv[axis], b = uv[3 + axis];
        const int from = axis ? miny : minx, to = axis ? maxy : maxx;
        double k = 1.0 / 16.0;
        bool exact = true;
        if (!fst) {
            double q = uv[5];
            if (q == 0.0) q = 1.0;
            k = static_cast<double>(1u << (axis ? (setup[15] >> 8) : (setup[15] & 0xFFu))) / q;
            exact = false;
        }
        int exponent;
        if (!(std::fabs(d) < 4096.0) || (d != 0.0 && std::frexp(std::fabs(d), &exponent) != 0.5) || to - from > 63 || !(std::fabs(a) < 32768.0) || !(std::fabs(b) < 32768.0) || (g_scale != 1 && g_scale != 2)) exact = false;
        const auto at = [&](double p) { return (a + (b - a) * (d != 0.0 ? (p - origin) / d : 0.0)) * k; };
        // upscaled, a sample stands for the centre of its place less half a pixel (shade_at), up to (1 - 1 / SCALE) / 2 before x
        const double centre = g_scale > 1 ? 0.5 / samples - 0.5 : 0.0;
        double u0 = at(static_cast<double>(from) + centre), u1 = at(static_cast<double>(to) + (samples - 1.0) / samples);
        if (u0 > u1) std::swap(u0, u1);
        const double m = exact ? 0.0 : 1.0 / 64.0;
        if (!(std::fabs(u0) < 1e6) || !(std::fabs(u1) < 1e6)) return false;
        int l = static_cast<int>(std::floor(u0 - m)), h = static_cast<int>(std::floor(u1 + m));
        if (bilinear) {
            l = std::min(l, static_cast<int>(std::floor(u0 - 0.5 - m)));
            h = std::max(h, static_cast<int>(std::floor(u1 - 0.5 + m)) + 1);
        }
        lo[axis] = l;
        hi[axis] = h;
    }
    return true;
}

// The coordinates one axis reaches through the wrap mode (the shader's wrap_coord) when the whole coordinates `a` to `b` are asked for. False when there would be more than 32.
bool tap_axis(std::uint32_t mode, int a, int b, int size, std::uint32_t minv, std::uint32_t maxv, int *out, int &n) {
    n = 0;
    if (b - a > 31 || (mode == 2 && maxv < minv)) return false;
    for (int t = a; t <= b; ++t) {
        int r;
        switch (mode) {
        case 0: r = t & (size - 1); break;
        case 1: r = std::clamp(t, 0, size - 1); break;
        case 2: r = std::clamp(t, static_cast<int>(minv), static_cast<int>(maxv)); break;
        default: r = static_cast<int>((static_cast<std::uint32_t>(t) & minv) | maxv); break;
        }
        bool seen = false;
        for (int i = 0; i < n && !seen; ++i) seen = out[i] == r;
        if (!seen) out[n++] = r;
    }
    return true;
}

// Calls visit(word) for every word of graphics memory that the texture reads of a sprite can touch (the same word may come more than once). False, with nothing
// visited, when they cannot be listed: not a sprite, not textured, or more than kExactPixels texels.
template <typename Visit>
bool sprite_reads(const std::uint32_t *rec, const std::uint32_t *setup, int minx, int miny, int maxx, int maxy, Visit visit) {
    if (g_swizzle.empty()) return false;
    int lo[2], hi[2], us[32], vs[32], nu, nv;
    if (!sprite_taps(rec, setup, minx, miny, maxx, maxy, lo, hi) ||
        !tap_axis((setup[7] >> 24) & 3u, lo[0], hi[0], 1 << (setup[15] & 0xFFu), setup[18] & 0xFFFFu, setup[18] >> 16, us, nu) ||
        !tap_axis((setup[7] >> 26) & 3u, lo[1], hi[1], 1 << (setup[15] >> 8), setup[19] & 0xFFFFu, setup[19] >> 16, vs, nv) || nu * nv > static_cast<int>(kExactPixels))
        return false;
    for (int j = 0; j < nv; ++j)
        for (int i = 0; i < nu; ++i) visit(word_at(setup + 25, static_cast<std::uint32_t>(us[i]), static_cast<std::uint32_t>(vs[j])));
    return true;
}

// A textured sprite whose draw program reads (u & MINU) | MAXU on an axis: the range its reads span is not the range of its corners.
bool region_repeat(const std::uint32_t *setup) { return (setup[0] & 2u) && ((((setup[7] >> 24) & 3u) == 3u) || (((setup[7] >> 26) & 3u) == 3u)); }

// The words from the first to the last that the texture reads of a sprite can touch, as a range of bytes; false when they cannot be listed.
bool sprite_read_range(const std::uint32_t *rec, const std::uint32_t *setup, int minx, int miny, int maxx, int maxy, Range &out) {
    std::uint32_t first = ~0u, last = 0;
    if (!sprite_reads(rec, setup, minx, miny, maxx, maxy, [&](std::uint32_t word) {
            first = std::min(first, word);
            last = std::max(last, word);
        }))
        return false;
    out = Range{};
    out.add(static_cast<std::uint64_t>(first) * 4, static_cast<std::uint64_t>(last) * 4 + 4);
    return true;
}

// Adds the words a sprite of the batch writes in the frame (every pixel of its box). False when the shape is no sprite, is larger than kExactPixels, or the frame is not a
// colour format. The depth buffer is not listed: a read that comes near it cuts the batch by pages (draw).
bool exact_add(const std::uint32_t *rec, const std::uint32_t *setup) {
    const std::uint32_t fpsm = setup[3];
    if ((rec[1] & kKindMask) != 1 || (fpsm != PSMCT32 && fpsm != PSMCT24 && fpsm != PSMCT16 && fpsm != PSMCT16S)) return false;
    const std::uint32_t x0 = rec[2] & 0xFFFFu, y0 = rec[2] >> 16, x1 = rec[3] & 0xFFFFu, y1 = rec[3] >> 16;
    if (x1 < x0 || y1 < y0 || static_cast<std::uint64_t>(x1 - x0 + 1) * (y1 - y0 + 1) > kExactPixels) return false;
    Exact &e = g_exact;
    for (std::uint32_t y = y0; y <= y1; ++y)
        for (std::uint32_t x = x0; x <= x1; ++x) {
            const std::uint32_t word = word_at(setup + 30, x, y);
            std::uint64_t &part = e.written[word >> 6];
            if (!part) e.dirty.push_back(word >> 6);
            part |= 1ull << (word & 63u);
        }
    return true;
}

void exact_fail() {
    exact_reset();
    g_exact.state = 2;
}

// Adds a region-repeat sprite's reads to the range the batch's snapshot has to cover; with `known` the range was just worked out by exact_clear.
void exact_reads(const std::uint32_t *rec, const std::uint32_t *setup, bool known) {
    Exact &e = g_exact;
    if (!region_repeat(setup)) return;
    Range r;
    if (known) r = e.pending;
    else if (!sprite_read_range(rec, setup, static_cast<int>(rec[2] & 0xFFFFu), static_cast<int>(rec[2] >> 16), static_cast<int>(rec[3] & 0xFFFFu), static_cast<int>(rec[3] >> 16), r)) {
        e.reads_ok = false;
        return;
    }
    e.reads.add(r.lo, r.hi);
}

// Called after a shape joined the batch: the set follows it, or is given up for this batch.
void exact_follow(const std::uint32_t *rec, const std::uint32_t *setup) {
    Exact &e = g_exact;
    const bool known = e.pending_valid;
    e.pending_valid = false;
    if (e.state != 1) return;
    const ExactTimer timer(1);
    if (!exact_add(rec, setup)) exact_fail();
    else exact_reads(rec, setup, known);
}

// True when the sprite about to join the batch (`rec` with its box, before it is appended) reads no word that a shape of the batch writes in the frame, so that every read of
// the batch copy is also what the shapes in drawing order would have read; `reads` is the range of bytes its reads span. False means a word is shared, or "cannot say": the old
// tests decide. (The depth buffer is judged by pages by the caller.)
bool exact_clear(const std::uint32_t *rec, const std::uint32_t *setup, int minx, int miny, int maxx, int maxy, Range &reads) {
    const GifWork::Scope sample(GifWork::hazards);
    Exact &e = g_exact;
    const ExactTimer timer(0);
    ++e.tests;
    e.pending_valid = false;
    if (g_swizzle.empty()) {
        ++e.refused;
        return false;
    }
    if (e.state == 0) {
        Batch &b = g_batch;
        if (e.written.empty()) e.written.assign(kMemorySize / 4 / 64, 0);
        e.state = 1;
        const std::size_t prims = b.prims.size() / kPrimWords;
        for (std::size_t i = 0; i < prims && e.state == 1; ++i) {
            const std::uint32_t *r = b.prims.data() + i * kPrimWords;
            const std::uint32_t *rs = b.setups.data() + r[0] * kSetupWords;
            if (!exact_add(r, rs)) exact_fail();
            else exact_reads(r, rs, false);
        }
    }
    bool shared = false;
    std::uint32_t first = ~0u, last = 0;
    if (e.state != 1 || !sprite_reads(rec, setup, minx, miny, maxx, maxy, [&](std::uint32_t word) {
            shared = shared || (e.written[word >> 6] >> (word & 63u)) & 1u;
            first = std::min(first, word);
            last = std::max(last, word);
        })) {
        ++e.refused;
        return false;
    }
    if (shared) {
        ++e.hazards;
        return false;
    }
    reads = Range{};
    reads.add(static_cast<std::uint64_t>(first) * 4, static_cast<std::uint64_t>(last) * 4 + 4);
    e.pending = reads;
    e.pending_valid = true;
    ++e.merged;
    return true;
}


WGPUStringView view(const char *s) { return WGPUStringView{s, WGPU_STRLEN}; }

std::uint32_t bits_per_pixel(std::uint32_t psm) {
    switch (psm) {
    case PSMCT24: case PSMZ24: return 24;
    case PSMCT16: case PSMCT16S: case PSMZ16: case PSMZ16S: return 16;
    case PSMT8: case PSMT8H: return 8;
    case PSMT4: case PSMT4HL: case PSMT4HH: return 4;
    default: return 32;
    }
}

void page_size(std::uint32_t psm, std::uint32_t &pw, std::uint32_t &ph) {
    switch (psm) {
    case PSMCT16: case PSMCT16S: case PSMZ16: case PSMZ16S: pw = 64; ph = 64; break;
    case PSMT8: pw = 128; ph = 64; break;
    case PSMT4: pw = 128; ph = 128; break;
    default: pw = 64; ph = 32; break;
    }
}

Range region(std::uint32_t bp, std::uint32_t bw, std::uint32_t psm, int x0, int y0, int x1, int y1) {
    std::uint32_t pw, ph;
    page_size(psm, pw, ph);
    const std::uint64_t per_row = std::max<std::uint32_t>(1, bw * 64 / pw);
    const auto page = [&](int x, int y) {
        return static_cast<std::uint64_t>(bp) * 256 + (static_cast<std::uint64_t>(std::max(x, 0)) / pw + static_cast<std::uint64_t>(std::max(y, 0)) / ph * per_row) * 8192;
    };
    Range r;
    r.add(std::min(page(x0, y0), static_cast<std::uint64_t>(bp) * 256), page(x1, y1) + 8192);
    return r;
}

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
    std::uint64_t uid;  // a number no other entry ever had: two uploads that find the same entry uploaded the same bytes (the decode cache's identities)
    std::array<std::uint32_t,10> destination{};
    std::uint64_t written_after{};
    std::uint64_t hd_lifetime{}, battle_lifetime{};
    std::weak_ptr<const at1::native_ui::HighGlyph> ink_owner{};
};

WGPUBuffer g_cache = nullptr;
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
std::uint64_t g_cache_uids = 0, g_cache_uid = 0;  // entries made so far; the uid of the entry the last cache_find / cache_insert gave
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
        g_cache_uid = e.uid;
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
    g_cache_ring.push_back({key, offset, words, n, g_serial, ++g_cache_uids});
    g_cache_uid = g_cache_uids;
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

bool reads_own_word(const std::uint32_t *rec, const std::uint32_t *setup) {
    const std::uint32_t fpsm = setup[3], tpsm = setup[14];
    if ((rec[1] & kKindMask) != 1 || (setup[0] & (16u | 16384u)) != 16u || setup[12] != setup[1] || setup[13] != setup[2]) return false;
    float f[6], uv[6];
    std::memcpy(f, rec + 4, sizeof f);
    std::memcpy(uv, rec + 15, sizeof uv);
    const float du = (uv[3] - uv[0]) / 16.0f, dv = (uv[4] - uv[1]) / 16.0f;
    if (f[2] == 0.0f || f[3] == 0.0f || std::fabs(du - f[2]) > 0.0005f * std::fabs(f[2]) || std::fabs(dv - f[3]) > 0.0005f * std::fabs(f[3])) return false;
    const int x0 = static_cast<int>(rec[2] & 0xFFFFu), y0 = static_cast<int>(rec[2] >> 16), x1 = static_cast<int>(rec[3] & 0xFFFFu), y1 = static_cast<int>(rec[3] >> 16);
    const auto texel = [](float a, float b, float origin, float span, int p) {
        return static_cast<int>(std::floor((a + (b - a) * ((static_cast<float>(p) - origin) / span)) / 16.0f));
    };
    for (const int y : {y0, y1})
        if (texel(uv[1], uv[4], f[1], f[3], y) != y) return false;
    const int ox = texel(uv[0], uv[3], f[0], f[2], x0) - x0;
    if (texel(uv[0], uv[3], f[0], f[2], x1) - x1 != ox) return false;
    const auto wide = [](std::uint32_t psm) { return psm == PSMCT32 || psm == PSMCT24 || psm == PSMT8H || psm == PSMT4HL || psm == PSMT4HH; };
    if (ox == 0) return tpsm == fpsm || (wide(fpsm) && wide(tpsm));
    const bool half = fpsm == PSMCT16 || fpsm == PSMCT16S;
    return half && tpsm == fpsm && (ox == 8 || ox == -8) && x1 - x0 < 8 && (x0 & 8) == (x1 & 8) && ((x0 ^ 8) == x0 + ox);
}

Range read_range(const std::uint32_t *rec, const std::uint32_t *setup, const Range &whole) {
    if ((rec[1] & kKindMask) != 1 || !(setup[0] & 16u)) return whole;
    // Wrap mode 3 (region repeat) reads (u & MINU) | MAXU, which need not lie between the corners of the sprite: the range is that of the words it can touch, else the whole texture.
    if (region_repeat(setup)) {
        Range r;
        return sprite_read_range(rec, setup, static_cast<int>(rec[2] & 0xFFFFu), static_cast<int>(rec[2] >> 16), static_cast<int>(rec[3] & 0xFFFFu), static_cast<int>(rec[3] >> 16), r) ? r : whole;
    }
    float uv[6];
    std::memcpy(uv, rec + 15, sizeof uv);
    const int u0 = static_cast<int>(std::floor(std::min(uv[0], uv[3]) / 16.0f)) - 1, u1 = static_cast<int>(std::ceil(std::max(uv[0], uv[3]) / 16.0f)) + 1;
    const int v0 = static_cast<int>(std::floor(std::min(uv[1], uv[4]) / 16.0f)) - 1, v1 = static_cast<int>(std::ceil(std::max(uv[1], uv[4]) / 16.0f)) + 1;
    const int tw = std::max(1 << (setup[15] & 0xFFu), static_cast<int>(setup[18] >> 16) + 1), th = std::max(1 << (setup[15] >> 8), static_cast<int>(setup[19] >> 16) + 1);
    if (u0 < 0 || v0 < 0 || u1 >= tw || v1 >= th) return whole;
    return region(setup[12], setup[13], setup[14], u0, v0, u1, v1);
}

Range pages(std::uint32_t bp, std::uint32_t bw, std::uint32_t psm, int x0, int y0, int x1, int y1) {
    std::uint32_t pw, ph;
    page_size(psm, pw, ph);
    const std::uint64_t per_row = std::max<std::uint32_t>(1, bw * 64 / pw);
    const auto page = [&](int x, int y) {
        return static_cast<std::uint64_t>(bp) * 256 + (static_cast<std::uint64_t>(std::max(x, 0)) / pw + static_cast<std::uint64_t>(std::max(y, 0)) / ph * per_row) * 8192;
    };
    Range r;
    r.add(page(x0, y0), page(x1, y1) + 8192);
    return r;
}

// source_memory.wgsl::copy_write wraps destination coordinates independently at 2048.
// Keep the same conservative page ranges, but for the rectangles it can
// actually address. One unwrapped range can miss an already displayed bank.
template<class Visitor>
void for_each_copy_write_range(std::uint32_t bp, std::uint32_t bw, std::uint32_t psm,
                               int x, int y, int width, int height, Visitor visit) {
    constexpr int span = 2048;
    const auto axis = [](int first, int count) {
        if (count >= span) return std::array{0, span - 1, 0, -1};
        const int end = first + count;
        return std::array{first, end < span ? end - 1 : span - 1, 0, end - span - 1};
    };
    const auto xs = axis(x, width), ys = axis(y, height);
    for (int j : {0, 2}) for (int i : {0, 2})
        if (xs[i] <= xs[i+1] && ys[j] <= ys[j+1])
            visit(pages(bp, bw, psm, xs[i], ys[j], xs[i+1], ys[j+1]));
}

bool scene_rgb_image_range(const Image &im, Range &range) {
    if ((im.dpsm!=PSMCT24 && im.dpsm!=PSMCT32) || !im.rrw || !im.total || im.total%im.rrw) return false;
    const auto rows=im.total/im.rrw;
    // Only ordinary, unaliased rectangles. Unknown wrapping keeps the original
    // rendered-source policy; the title's 16x16 IMAGE tiles satisfy these gates.
    if (im.dsax+im.rrw>std::min(2048u,std::max(1u,im.dbw)*64u) || im.dsay+rows>2048u)
        return false;
    range=pages(im.dbp,im.dbw,im.dpsm,im.dsax,im.dsay,im.dsax+im.rrw-1,im.dsay+rows-1);
    return range.lo<range.hi && range.hi<=kMemorySize;
}

void scene_rgb_reset() {
    g_scene_rgb_uploads.reset();
    // A partially received IMAGE must not certify bytes from before a state load.
    g_image.rgb_uninterrupted=false;
}

void mark_rendered(const Range &r) {
    if (r.hi<=r.lo) return;
    fmv_written(r);
    // TBP/DBP can start between page boundaries. Include the trailing partial
    // page as well, including a physical 4 MiB wrap.
    const auto first=r.lo>>13, last=(r.hi-1)>>13;
    for (auto page=first; page<=last && page-first<512; ++page) g_rendered[page&511u] = true;
    if (!g_pc_scene) return;
    g_scene_rgb_uploads.invalidate(r.lo,r.hi);
    // IMAGE data can arrive in chunks. If a writer intervenes after a prefix,
    // completion cannot certify that prefix again. Earlier queued writers may
    // flush before the first chunk and are safely replaced by the whole IMAGE.
    if (g_image.active && g_image.done && g_image.rgb_uninterrupted) {
        Range image;
        if (scene_rgb_image_range(g_image,image)) {
            const auto first=r.lo>>13, span=((r.hi-1)>>13)-first;
            for (auto page=image.lo>>13; page<=(image.hi-1)>>13; ++page)
                if (((page-first)&511u)<=span) { g_image.rgb_uninterrupted=false; break; }
        }
    }
}

bool rendered(const Range &r) {
    if (r.hi<=r.lo) return false;
    const auto first=r.lo>>13, last=(r.hi-1)>>13;
    for (auto page=first; page<=last && page-first<512; ++page)
        if (g_rendered[page&511u]) return true;
    return false;
}

// Source upload and palette identities serve native material provenance.
constexpr bool g_source_identity = true;

void fmt_words(std::uint32_t psm, std::uint32_t bp, std::uint32_t bw, std::uint32_t *out);
#include "at1_hd_gpu.inc"

std::uint64_t mix64(std::uint64_t a, std::uint64_t b) {
    std::uint64_t z = a ^ (b + 0x9E3779B97F4A7C15ull + (a << 6) + (a >> 2));
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

struct Identities {
    std::uint64_t block[16384] = {}, block_seq[16384] = {};  // a block's own number and when it was set
    std::uint64_t page[512] = {}, page_seq[512] = {};        // a page's number and when it was set: newer than a block's own, it is the block's
    std::uint64_t touched[512] = {};                         // the last write of any kind into the page
    std::uint64_t block_write[512] = {};                     // the last write of a block's own number in the page
    bool page_drawn[512] = {};
    std::uint64_t seq = 0, fresh = 0;
    std::vector<std::array<std::uint64_t, 32>> slot;  // palette slots: the number of each group of 16 entries
} g_id;

std::uint64_t fresh_id() { return mix64(0xF7E5Bull, ++g_id.fresh) | 1; }

inline std::uint64_t block_id(std::uint32_t b, bool &drawn) {
    const std::uint32_t p = b >> 5;
    if (g_id.page_seq[p] > g_id.block_seq[b]) {
        drawn = drawn || g_id.page_drawn[p];
        return mix64(g_id.page[p], b);
    }
    return g_id.block[b];
}

// Every page the bytes lo .. hi - 1 lie in gets a new number.
void stamp_pages(const Range &r, bool drawn) {
    if (r.hi <= r.lo) return;
    const std::uint64_t first = r.lo >> 13, last = (r.hi - 1) >> 13;
    for (std::uint64_t q = first; q <= last && q - first < 512; ++q) {
        const std::uint32_t p = static_cast<std::uint32_t>(q & 511u);
        g_id.page[p] = fresh_id();
        g_id.page_seq[p] = g_id.touched[p] = ++g_id.seq;
        g_id.page_drawn[p] = drawn;
    }
}

// The blocks of the rectangle x0..x1, y0..y1 of a format (fmt_words `f`), one call per block-sized cell: fn(block, cell x0, y0, x1, y1). A block of
// the GS holds a whole aligned cell of 8 x 8 (32-bit), 16 x 8 (16-bit), 16 x 16 (8-bit) or 32 x 16 (4-bit) pixels.
template <typename Fn> void for_cells(const std::uint32_t *f, std::uint32_t x0, std::uint32_t y0, std::uint32_t x1, std::uint32_t y1, Fn &&fn) {
    const std::uint32_t pws = f[3] & 15u, phs = (f[3] >> 4) & 15u;
    const std::uint32_t bw = pws == 7 ? (phs == 7 ? 32u : 16u) : (phs == 6 ? 16u : 8u), bh = pws == 7 ? 16u : 8u;
    for (std::uint32_t cy = y0 / bh; cy <= y1 / bh; ++cy)
        for (std::uint32_t cx = x0 / bw; cx <= x1 / bw; ++cx) fn(word_at(f, cx * bw, cy * bh) >> 6, cx * bw, cy * bh, cx * bw + bw - 1, cy * bh + bh - 1);
}

void scene_rgb_completed_image(const Image &im) {
    Range range;
    if (!g_pc_scene || !im.rgb_uninterrupted || im.done<im.total || !scene_rgb_image_range(im,range)) return;
    const auto x1=im.dsax+im.rrw-1, y1=im.dsay+im.total/im.rrw-1;
    std::uint32_t format[5];
    fmt_words(im.dpsm,im.dbp,im.dbw,format);
    for_cells(format,im.dsax,im.dsay,x1,y1,
              [&](std::uint32_t block,std::uint32_t x0,std::uint32_t y0,std::uint32_t xend,std::uint32_t yend) {
        if (x0>=im.dsax && y0>=im.dsay && xend<=x1 && yend<=y1)
            g_scene_rgb_uploads.uploaded_block(block,im.dpsm==PSMCT32);
    });
}

void everything_fresh() {
    stamp_pages(Range{0, kMemorySize}, false);
    for (auto &s : g_id.slot)
        for (auto &g : s) g = fresh_id();
}

// A host-to-local upload (`rec` as queue_upload builds it: dbp, dbw, dpsm, dsax, dsay, rrw, done, pixels, offset, lead bits, bits per pixel) of
// bytes whose number is `content`.
void id_upload(const std::uint32_t *rec, std::uint64_t content) {
    const std::uint32_t rrw = rec[5], done = rec[6], pixels = rec[7], psm = rec[2];
    if (!rrw || !pixels) return;
    const std::uint32_t x0 = rec[3], x1 = rec[3] + rrw - 1, y0 = rec[4] + done / rrw, y1 = rec[4] + (done + pixels - 1) / rrw;
    if (x1 > 2047 || y1 > 2047) {  // wraps around the 2048 x 2048 space: not followed, everything counts as written
        everything_fresh();
        return;
    }
    const std::uint32_t full0 = rec[4] + (done + rrw - 1) / rrw, full_end = rec[4] + (done + pixels) / rrw;  // the rows written whole
    const bool whole_words = psm != 0x01 && psm != 0x31 && psm != 0x1B && psm != 0x24 && psm != 0x2C;
    std::uint64_t chunk = mix64(content, 0x0B10Cull);
    for (int k : {0, 1, 2, 3, 4, 5, 6, 7, 9}) chunk = mix64(chunk, rec[k]);
    chunk = mix64(chunk, rec[10] & 0x7FFFFFFFu);
    std::uint32_t f[5];
    fmt_words(psm, rec[0], rec[1], f);
    for_cells(f, x0, y0, x1, y1, [&](std::uint32_t b, std::uint32_t cx0, std::uint32_t cy0, std::uint32_t cx1, std::uint32_t cy1) {
        const bool full = whole_words && cx0 >= x0 && cx1 <= x1 && cy0 >= full0 && cy1 < full_end;
        bool drawn = false;
        g_id.block[b] = (full ? mix64(chunk, b) : mix64(mix64(block_id(b, drawn), chunk), b)) | 1;
        g_id.block_seq[b] = ++g_id.seq;
        g_id.touched[b >> 5] = g_id.block_write[b >> 5] = g_id.seq;
    });
}

std::uint64_t bytes_id(const std::uint8_t *p, std::size_t n) {
    std::uint64_t h = mix64(0xB17E5ull, n), v;
    std::size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        std::memcpy(&v, p + i, 8);
        h = mix64(h, v);
    }
    v = 0;
    std::memcpy(&v, p + i, n - i);
    return mix64(h, v) | 1;
}

// A palette load (`rec` as load_clut builds it: from slot, to slot, cbp, cpsm, csm, csa, 8-bit, cbw, cou, cov), as the load program in source_memory.wgsl does it.
void id_clut(const std::uint32_t *rec) {
    const std::uint32_t cpsm = rec[3], csm = rec[4], csa = rec[5], entries = rec[6] ? 256u : 16u;
    std::uint64_t h = 0xC1u;
    for (int k = 2; k < 10; ++k) h = mix64(h, rec[k]);
    std::uint32_t f[5];
    fmt_words(cpsm, rec[2], csm ? rec[7] : 1u, f);
    const auto fold = [&](std::uint32_t b, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t) {
        bool drawn = false;
        h = mix64(h, block_id(b, drawn));
    };
    if (csm) for_cells(f, rec[8] * 16, rec[9], rec[8] * 16 + entries - 1, rec[9], fold);
    else if (entries == 256) for_cells(f, 0, 0, 15, 15, fold);
    else for_cells(f, 0, 0, 7, 1, fold);
    h |= 1;
    std::array<std::uint64_t, 32> next = g_id.slot[rec[0] % kClutSlots];
    if (csm)
        for (std::uint32_t g = 0; g < entries / 16; ++g) next[(csa + g) & 31u] = mix64(h, g);
    else if (entries == 256)
        for (std::uint32_t g = 0; g < 16; ++g) next[g] = mix64(h, g);
    else next[csa & 15u] = h;
    g_id.slot[rec[1] % kClutSlots] = next;
}

// One certificate for the CURRENT raw slot, not a content-hash palette cache.
// Only an identical last effective load can be idempotent: every other load
// still copies all 512 entries and preserves the inherited historical tail.
struct CurrentClut {
    std::array<std::uint32_t, 8> source{};
    std::array<std::uint16_t, 32> pages{};
    std::uint32_t count = 0, slot = ~0u;
    std::uint64_t seq = 0;
    bool valid = false, legacy = false;
    at1::hd::Consumer::PaletteObservation hd{}, battle{};
} g_current_clut;
std::uint64_t g_clut_requests = 0, g_clut_reused = 0;

bool clut_batch_reference() {
    static const bool reference = os::env("AT1_CLUT_BATCH_REFERENCE") == "1";
    return reference;
}

struct ClutObservationEpoch {
    std::uint64_t serial = 0;
    std::uint32_t would_reuse = 0;
} g_clut_observation;

bool observe_locale_clut() {
    static const bool enabled = os::env("PS2_CLUT_OBSERVE_REUSE") == "1" && ps2::hitch::on();
    return enabled && g_hd.locale_only_palette_tracking();
}

bool clut_source_trackable(const std::uint32_t *rec) {
    return g_source_identity && !g_swizzle.empty() &&
           (rec[3] == PSMCT32 || rec[3] == PSMCT16 || rec[3] == PSMCT16S);
}

bool clut_pages_unchanged(std::span<const std::uint16_t> pages_read, std::uint64_t seq) {
    Range fb, z;
    if (!g_batch.prims.empty()) {
        const auto &b = g_batch;
        fb = pages(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy);
        if (b.zwrite || (clut_batch_reference() && b.zte))
            z = pages(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy);
    }
    const auto contains_page = [](const Range &r, std::uint16_t p) {
        // Physical pages, including unaligned bases and 4 MiB wrap.
        return r.hi > r.lo && ((std::uint64_t(p) - (r.lo >> 13)) & 511u) <= ((r.hi - 1) >> 13) - (r.lo >> 13);
    };
    for (const auto p : pages_read) {
        // Upload/copy/flushed-draw/state writes are already stamped. An OPEN
        // batch is not: reject its possible writes before avoiding queue_pre.
        if (g_id.touched[p] > seq || contains_page(fb, p) || contains_page(z, p)) return false;
    }
    return true;
}

bool current_clut_source_unchanged(const std::uint32_t *rec) {
    const auto &m = g_current_clut;
    return m.valid && clut_source_trackable(rec) && m.slot == g_clut_slot &&
           std::equal(rec + 2, rec + 10, m.source.begin()) &&
           clut_pages_unchanged({m.pages.data(), m.count}, m.seq);
}

bool current_clut_reusable(const std::uint32_t *rec) {
    return g_current_clut.legacy && !g_hd.enabled() && current_clut_source_unchanged(rec);
}

void remember_current_clut(const std::uint32_t *rec, bool observe) {
    auto &m = g_current_clut;
    m.legacy = !g_hd.enabled();
    m.valid = (m.legacy || observe) && clut_source_trackable(rec);
    if (!m.valid) return;
    if (observe) {
        m.hd = g_hd.palette_observation();
        m.battle = g_battle_probe.palette_observation();
    }
    std::copy(rec + 2, rec + 10, m.source.begin());
    m.slot = rec[1]; m.seq = g_id.seq; m.count = 0;
    std::uint32_t f[5];
    fmt_words(rec[3], rec[2], rec[4] ? rec[7] : 1u, f);
    const auto visit = [&](std::uint32_t block, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t) {
        const auto p = static_cast<std::uint16_t>(block >> 5);
        if (std::find(m.pages.begin(), m.pages.begin() + m.count, p) != m.pages.begin() + m.count) return;
        if (m.count == m.pages.size()) { m.valid = false; return; }
        m.pages[m.count++] = p;
    };
    // Same source cells as id_clut / WGSL clut_read, not just CBP's page.
    const auto entries = rec[6] ? 256u : 16u;
    if (rec[4]) for_cells(f, rec[8] * 16, rec[9], rec[8] * 16 + entries - 1, rec[9], visit);
    else if (rec[6]) for_cells(f, 0, 0, 15, 15, visit);
    else for_cells(f, 0, 0, 7, 1, visit);
}

// Native latch interning for the complete lower half written by CT32 CSM1
// 8-bit loads. GS intake still owns the game's TEX0/CLD effects. Published
// slots are immutable for this submit and all readers use the selected slot.
// The upper half is inherited, not part of the TEX0 source identity.
struct NativeClutLatch {
    std::uint64_t serial = 0, inheritance = 0, seq = 0;
    std::uint32_t cbp = 0, slot = 0, count = 0;
    std::array<std::uint16_t, 4> pages{}; // 16x16 CT32 spans four swizzle blocks
    struct Shadow {
        std::uint64_t lifetime, source;
        bool operator==(const Shadow &) const = default;
    } hd{}, battle{};

    std::span<const std::uint16_t> source_pages() const { return {pages.data(), count}; }
    Shadow shadow(const at1::hd::Consumer &consumer) const {
        std::uint64_t rev = 0;
        for (const auto p : source_pages()) rev = std::max(rev, consumer.palette_source_revision(p));
        return {consumer.palette_lifetime(), rev};
    }
};
std::array<NativeClutLatch, 32> g_native_clut_latches;
std::uint64_t g_clut_inheritance = 0, g_clut_native_rebound = 0;

NativeClutLatch &native_clut_latch(std::uint32_t cbp) {
    return g_native_clut_latches[(cbp ^ (cbp >> 5) ^ (cbp >> 10)) & (g_native_clut_latches.size() - 1)];
}

void remember_native_clut(std::uint32_t cbp, std::uint32_t slot) {
    auto &l = native_clut_latch(cbp);
    l = {g_serial, g_clut_inheritance, g_id.seq, cbp, slot};
    std::uint32_t f[5];
    fmt_words(PSMCT32, cbp, 1, f);
    for_cells(f, 0, 0, 15, 15, [&](std::uint32_t block, auto, auto, auto, auto) {
        const auto p = static_cast<std::uint16_t>(block >> 5);
        const auto end = l.pages.begin() + l.count;
        if (std::find(l.pages.begin(), end, p) == end) l.pages[l.count++] = p;
    });
    l.hd = l.shadow(g_hd);
    l.battle = l.shadow(g_battle_probe);
}

// The palette groups a set-up's texture reads (convert in source_memory.wgsl): 0 to 255 for 8-bit indices, the 16 entries at CSA for 4-bit ones.
void reset_source_identities() {
    if (g_id.slot.empty()) g_id.slot.assign(kClutSlots, {});
    everything_fresh();
}

std::uint32_t mip_top_of(const std::uint32_t *mip);
Range mip_range(const std::uint32_t *setup, const std::uint32_t *mip, std::uint32_t top);

// TEX1 metadata does not necessarily select another level or another filter.
// Admit only setups for which the GS mip shader always takes the same base
// path as the PC shader. The compatibility path still receives its whole table.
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

bool scene_static_sprite_texture(const std::uint32_t *setup, const std::uint32_t *rec) {
    std::array<std::uint32_t,2> bounds;
    if (!native_sprite_sampling::unit_texel_centers(setup,rec,bounds) &&
        !native_sprite_sampling::doubled_point_texel_centers(setup,rec,bounds)) return false;
    // Title strips upload 640x32 pixels into a nominal 1024x32 texture. The
    // unused allocation tail is not sampled, and may belong to another target.
    const auto source=pages(setup[12],setup[13],setup[14],bounds[0]&65535u,bounds[1]&65535u,
                            bounds[0]>>16,bounds[1]>>16);
    if (source.lo>=source.hi || source.hi>kMemorySize) return false;
    // Positive upload provenance is stronger than the legacy page heuristic:
    // partial uploads may clear g_rendered, while CT24 preserves native alpha.
    // Check the sampled blocks, not all padding in their swizzled pages.
    // A 16-texel film strip in a 64-texel-pitch allocation never writes
    // the other 48 columns. CT32 must prove all lanes of the sampled words.
    bool uploaded=true;
    for_cells(setup+25,bounds[0]&65535u,bounds[1]&65535u,bounds[0]>>16,bounds[1]>>16,
              [&](std::uint32_t block,auto...) {
        const auto at=std::uint64_t(block)*256;
        uploaded &= g_scene_rgb_uploads.covers(at,at+256,setup[14]==PSMCT32);
    });
    return uploaded;
}

std::uint32_t snapshot_batch(std::uint32_t prims, std::uint32_t &lo, std::uint32_t &hi) {
    Batch &b = g_batch;
    lo = hi = 0;
    if (g_title_backdrop.batch || g_batch_reads.empty()) return 0;
    const Range fb = pages(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy);
    const Range z = pages(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy);
    const auto written = [&](const Range &t) { return vram_overlaps(t, fb) || (b.zwrite && vram_overlaps(t, z)); };
    bool any = false;
    for (const Range &t : g_batch_reads) any = any || written(t);
    if (!any) return 0;
    Range shared;
    const auto physical = [](const Range &r) {
        std::array<Range,2> parts{};
        if (r.hi<=r.lo) return parts;
        const auto bytes=r.hi-r.lo;
        if (bytes>=kMemorySize) { parts[0]={0,kMemorySize}; return parts; }
        const auto lo=r.lo&(kMemorySize-1u), hi=lo+bytes;
        parts[0]={lo,std::min<std::uint64_t>(hi,kMemorySize)};
        if (hi>kMemorySize) parts[1]={0,hi-kMemorySize};
        return parts;
    };
    for (std::uint32_t i = 0; i < prims; ++i) {
        const std::uint32_t *rec = b.prims.data() + i * kPrimWords;
        const std::uint32_t *setup = b.setups.data() + rec[0] * kSetupWords;
        const std::uint32_t *mip = b.any_mip && (rec[0] + 1) * kMipWords <= b.mips.size() ? b.mips.data() + rec[0] * kMipWords : nullptr;
        const std::uint32_t top = mip ? mip_top_of(mip) : 0u;
        if (!(setup[0] & 2u) || (!top && reads_own_word(rec, setup))) continue;
        const int tw = std::max(1 << (setup[15] & 0xFFu), static_cast<int>(setup[18] >> 16) + 1), th = std::max(1 << (setup[15] >> 8), static_cast<int>(setup[19] >> 16) + 1);
        const Range whole = region(setup[12], setup[13], setup[14], 0, 0, tw - 1, th - 1);
        const bool listed = !top && (rec[1] & kKindMask) == 1 && region_repeat(setup) && g_exact.state == 1 && g_exact.reads_ok;  // the word sets know what such sprites read (exact_reads)
        Range t = top ? whole : listed ? g_exact.reads : read_range(rec, setup, whole);
        if (top) {  // a shape that reads mip levels: the whole of every level it can reach (mip_range)
            const Range levels = mip_range(setup, mip, top);
            t.add(levels.lo, levels.hi);
        }
        for (const Range *w : {&fb, b.zwrite ? &z : nullptr}) {
            if (!w || !vram_overlaps(t,*w)) continue;
            if (t.hi<=kMemorySize && w->hi<=kMemorySize) {
                shared.add(std::max(t.lo,w->lo),std::min(t.hi,w->hi));
                continue;
            }
            // The shader snapshots physical word offsets. Intersect both
            // wrapped pieces before joining their bounded copy envelope.
            for (const auto &read:physical(t)) for (const auto &write:physical(*w))
                if (read.overlaps(write.lo,write.hi))
                    shared.add(std::max(read.lo,write.lo),std::min(read.hi,write.hi));
        }
    }
    if (shared.lo >= shared.hi) return 0;
    lo = static_cast<std::uint32_t>(std::min<std::uint64_t>(shared.lo, kMemorySize) / 4);
    hi = static_cast<std::uint32_t>(std::min<std::uint64_t>(shared.hi, kMemorySize) / 4);
    if (hi <= lo) return 0;
    const std::uint32_t words = (hi - lo) * g_scale * g_scale;
    return words;
}

void reset_batch() {
    if(hse::raster_count && !g_shapes.empty())hse::raster_discard_open(g_serial,g_shapes.begin);
    Batch &b = g_batch;
    exact_reset();
    b.prims.clear();
    b.portrait_count = 0;
    b.pointer_count=0;b.pointer_overflow=false;
    b.party_count = 0;
    b.actor_tip={};
    b.party_overflow = false;
    b.scene_only.clear();
    b.across_clut = false;
    b.portrait_overflow = false;
    b.fringe.present = b.fringe.refused = false;
    b.fringe_proof.reset();
    b.setups.clear();
    b.hd.clear();
    b.battle_caption.clear();
    b.mips.clear();
    b.any_mip = false;
    b.setup_serial = 0;
    g_batch_reads.clear();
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

// These intervals enclose real swizzled words. Compare after the 4 MiB
// physical wrap, and in the lanes actually read (4HL indices, full CT32 CBP).
static bool fringe_write_overlap(const FringeProof &proof, const Range &write, std::uint32_t mask) {
    if (!mask || write.hi <= write.lo) return false;
    const auto overlaps = [&](const Range &read) {
        const auto length = write.hi - write.lo;
        const auto lo = write.lo % kMemorySize, hi = lo + length;
        return length >= kMemorySize || read.overlaps(lo,hi) ||
            (hi > kMemorySize && read.overlaps(0,hi-kMemorySize));
    };
    return overlaps(proof.palette) || ((mask & 0x0f000000u) && overlaps(proof.indices));
}

static std::uint32_t fringe_transfer_mask(std::uint32_t psm) {
    if (psm == PSMT4HL) return 0x0f000000u;
    if (psm == PSMT4HH) return 0xf0000000u;
    if (psm == PSMT8H) return 0xff000000u;
    return hd_write_mask(psm);
}

static bool fringe_pre_overlap(const FringeProof &proof, const PreOp &op) {
    if (op.clut) return false; // slot write only; fringe reads its own CBP
    const auto mask = fringe_transfer_mask(op.rec[2]);
    if (op.rect_unaliased) return fringe_write_overlap(proof,op.range,mask);
    bool hit = false;
    for_each_copy_write_range(op.rec[0],op.rec[1],op.rec[2],int(op.x0),int(op.y0&2047u),
        int(op.x1-op.x0+1),int(op.y1-op.y0+1),[&](const Range &r) { hit |= fringe_write_overlap(proof,r,mask); });
    return hit;
}

static bool fringe_pending_clear(const FringeProof &proof) {
    const auto &im = g_image;
    bool hit = false;
    // Active IMAGE may hold a suffix not represented by PreOp. Enclose the
    // full destination, including coordinate and physical wraps.
    if (im.active && im.rrw)
        for_each_copy_write_range(im.dbp,im.dbw,im.dpsm,im.dsax,im.dsay,im.rrw,im.total/im.rrw,
            [&](const Range &r) { hit |= fringe_write_overlap(proof,r,fringe_transfer_mask(im.dpsm)); });
    return !hit && (!g_pre_has_upload ||
        std::none_of(g_pre.begin(), g_pre.end(), [&](const PreOp &op) { return fringe_pre_overlap(proof,op); }));
}

static bool fringe_prefix_clear(const FringeProof &proof, const Batch &b, std::size_t count) {
    if (count > b.prims.size()/kPrimWords) return false;
    for (std::size_t i=0; i<count; ++i) {
        const auto *r = b.prims.data()+i*kPrimWords;
        if (r[0] >= b.setups.size()/kSetupWords) return false;
        const auto *s = b.setups.data()+r[0]*kSetupWords;
        const auto written = [&](unsigned bp,unsigned psm) {
            return pages(bp,s[2],psm,r[2]&65535u,r[2]>>16,r[3]&65535u,r[3]>>16);
        };
        auto color = hd_write_mask(s[3]);
        if (s[3] == PSMCT32 || s[3] == PSMCT24) color &= ~s[4];
        if (fringe_write_overlap(proof,written(s[1],s[3]),color) ||
            ((s[0] & (512u|32u)) == 512u && fringe_write_overlap(proof,written(s[5],s[6]),hd_write_mask(s[6]))))
            return false;
    }
    return true;
}

static const std::uint32_t *fringe_prefix_setup(const Batch &b) {
    if (b.prims.empty()) return nullptr;
    const auto si = b.prims.data()[0];
    return si < b.setups.size()/kSetupWords ? b.setups.data()+si*kSetupWords : nullptr;
}

static bool fringe_proof_current(const FringeProof &proof, const Batch &b, std::size_t prefix) {
    const auto &position = proof.position;
    return proof.serial == g_serial && position.lifetime &&
        (!position.awaiting_clear || prefix == proof.prefix) &&
        position == hw::scene_fringe_position(position.material,fringe_prefix_setup(b)) &&
        g_hd.fringe_shadow_unchanged(proof.shadow,position.material.tex0,proof.rect) &&
        fringe_pending_clear(proof) && fringe_prefix_clear(proof,b,prefix);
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
// Slots cannot wrap back to a live destination within a 512-load submit.
enum ClutUse : std::uint8_t { clut_unseen, clut_direct, clut_keep };
std::array<ClutUse,kClutSlots> g_clut_use{};
void note_clut_setup(const std::uint32_t *s) {
    auto &use = g_clut_use[s[22] % kClutSlots];
    const bool backdrop = s[14] == PSMCT24 && s[13] == 10u && s[15] == (10u | 5u << 8);
    if (!(s[0] & 2u) || (s[14] != PSMCT16 && !backdrop)) use = clut_keep;
    else if (use == clut_unseen) use = clut_direct;
}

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

static std::optional<::at1::wgpu_scene::RGB24WholeLayer> title_whole_coat() {
    const auto &title=g_title_backdrop;
    if ((title.batch_layer!=hw::TitleLayer::begin && title.batch_layer!=hw::TitleLayer::end) ||
        !title.batch_state || !title.batch_vertices || !title.batch || title.batch_material!=hw::kOwnedRgba ||
        title.batch->format!=4 || title.batch->width!=640 || title.batch->height!=448 ||
        title.batch->blocks.size()!=640u*448u) return {};
    const auto &s=*title.batch_state;
    const auto &c=s.ctx[0];
    const auto *v=title.batch_vertices;
    const auto a=c.test;
    const auto fbp=c.frame&511u;
    const bool tcc=(c.tex0>>34)&1u;
    const bool linear=(c.tex1>>5)&1u;
    // Authenticate the effective state of the original whole-image kick,
    // not just the title input transaction. Adjacent LOp/reader proof belongs
    // to hwdraw. Unsupported sampler, target or gamma/tint tests stay there.
    if (!(s.prmodecont&1u) || (s.prim&0x7ffu)!=0x156u || s.dthe || s.pabe || s.scanmsk || !(s.colclamp&1u) ||
        (fbp!=0 && fbp!=140) || c.frame!=(fbp|(10ull<<16)|(1ull<<24)) ||
        (c.alpha&255u)!=0x44u || c.fba || (a&0x4001u) || ((a&0x10000u) && ((a>>17)&3u)!=1u) ||
        !((c.zbuf>>32)&1u) || (c.clamp&0xau) || ((c.tex1>>2)&7u) ||
        ((c.tex0>>20)&63u)!=PSMCT24 || ((c.tex0>>35)&3u)!=0u ||
        (tcc && ((s.texa&255u)!=128u || (s.texa&0x8000u))) ||
        (c.scissor&0x07ff07ff07ff07ffull)!=((639ull<<16)|(447ull<<48)) ||
        v[0].x!=(c.xyoffset&0xffffu) || v[0].y!=((c.xyoffset>>32)&0xffffu) ||
        v[1].x!=v[0].x+640*16 || v[1].y!=v[0].y+448*16 ||
        v[0].u!=8 || v[0].v!=8 || v[1].u!=640*16+8 || v[1].v!=448*16+8) return {};
    const auto rgba=[](const auto &p) { return p.r|(std::uint32_t(p.g)<<8)|(std::uint32_t(p.b)<<16)|(std::uint32_t(p.a)<<24); };
    if (rgba(v[0])!=rgba(v[1]) || (title.batch_layer==hw::TitleLayer::begin ? rgba(v[0])!=0x80808080u : v[0].a>=128u)) return {};
    return ::at1::wgpu_scene::RGB24WholeLayer{
        {{title.batch,title.batch->blocks.data()},title.batch->blocks.size()},
        {rgba(v[0]),static_cast<std::uint32_t>(c.alpha),static_cast<std::uint32_t>(a),0},linear};
}

static hw::SceneBatch scene_input(const Batch &b,const std::uint32_t *shapes,std::uint32_t count) {
    hw::scene_position(static_cast<std::uint32_t>(g_commands.size()));
    return {shapes,count,b.setups.data(),static_cast<std::uint32_t>(b.setups.size()/kSetupWords),
        b.fbp,b.fbw,b.fpsm,b.zbp,b.zpsm,b.zte,b.zwrite,
        b.minx,b.miny,b.maxx,b.maxy,nullptr,0,frame_count()};
}

static void record_scene_input(const Batch &b,hw::SceneBatch batch,std::uint32_t material) {
    batch.input_source=ps2::gs::input_source_frame();
    batch.audit_wide=batch.wide_only && scene_audit_includes(batch.frame);
    batch.mipmaps={b.mips.data(),b.mips.size()};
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
        if (g_title_backdrop.batch) return title_material(g_serial);
        return plan_hd(prims);
    }();
    const std::uint32_t prim_offset = static_cast<std::uint32_t>(b.prims.begin);  // the records stay where draw() wrote them (g_shapes, kept by commit() below); place_shapes adds the arena's size at submit
    for (std::size_t i = 0; i < b.setups.size(); i += kSetupWords) note_clut_setup(b.setups.data()+i);
    const std::uint32_t setup_offset = arena_append(b.setups.data(), b.setups.size() * 4);
    // The mipmap table only when a setup of the batch has one (the draw program then reads it for every setup; prm 9 is ~0 otherwise)
    const std::uint32_t mip_offset = b.any_mip && b.mips.size() / kMipWords == b.setups.size() / kSetupWords ? arena_append(b.mips.data(), b.mips.size() * 4) : 0xFFFFFFFFu;
    std::uint32_t snapshot_lo, snapshot_hi;
    revalidate_batch_fringe(b,original_prims,original_setup_words,prims,hd_offset);
    snapshot_batch(prims, snapshot_lo, snapshot_hi);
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
        lb.title_layer=g_title_backdrop.batch_layer;
        if (same_ordinals && scene_count==1 && !lb.frozen_snapshot) lb.title_coat=title_whole_coat();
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
    if (stat::g_on) {
        stat::batch(prims, kWhyName[g_why]);
        if (!g_batch_log) g_why = kWhyFlush;
    }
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
    hd_written(pages(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy), b.fpsm);
    if (b.zwrite) hd_written(pages(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy), b.zpsm);
    mark_rendered(pages(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy));
    if (b.zwrite) mark_rendered(pages(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy));
    if (g_source_identity) {  // source material identities advance after this batch's readers
        stamp_pages(pages(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy), true);
        if (b.zwrite) stamp_pages(pages(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy), true);
    }

    b.prims.commit();
    reset_batch();
}

[[gnu::noinline]] void batch_ranges_now() {
    Batch &b = g_batch;
    b.rx0 = b.minx;
    b.ry0 = b.miny;
    b.rx1 = b.maxx;
    b.ry1 = b.maxy;
    b.fb_range = region(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy);
    b.z_range = region(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy);
}

// The ranges are made again only when the batch's box grew; the check is inlined, as draw() asks for every textured shape.
[[gnu::always_inline]] inline void batch_ranges() {
    const Batch &b = g_batch;
    if (b.rx0 == b.minx && b.ry0 == b.miny && b.rx1 == b.maxx && b.ry1 == b.maxy) return;
    batch_ranges_now();
}

bool batch_conflict(const Range &r, bool clut) {
    Batch &b = g_batch;
    if (b.prims.empty()) return false;
    if (clut && !clut_batch_reference()) {
        // A palette load only reads VRAM and writes a new, unreferenced CLUT
        // slot. Its dependencies on pending primitives are color/depth
        // writes, not depth or texture reads. The usual region()
        // includes all pages from the buffer base; use the actual covered
        // page envelope instead. Leave physical wrapping to the ordered path.
        const auto writes_source = [&](std::uint32_t bp, std::uint32_t psm) {
            const auto dst = pages(bp, b.fbw, psm, b.minx, b.miny, b.maxx, b.maxy);
            return dst.hi > kMemorySize || dst.overlaps(r.lo, r.hi);
        };
        return writes_source(b.fbp, b.fpsm) || (b.zwrite && writes_source(b.zbp, b.zpsm));
    }
    batch_ranges();
    if (vram_overlaps(b.fb_range, r)) return true;
    if (b.zte && vram_overlaps(b.z_range, r)) return true;
    if (!clut)
        for (const Range &t : g_batch_reads)
            if (vram_overlaps(t, r)) return true;
    return false;
}

void emit_pre() {
    const GifWork::Scope sample(GifWork::upload);
    UploadCoverage coverage;
    constexpr std::size_t kCoverageFrom = 32; // small groups keep the cheap original loop
    std::size_t i = 0;
    while (i < g_pre.size()) {
        const PreOp &first = g_pre[i];
        const bool clut = first.clut;
        bool covered = !clut && first.rect_unaliased;
        bool coverage_initialized = false;
        // Unaliased chunks of one IMAGE advance through disjoint pixels even
        // when their enclosing rectangles (and coverage cells) overlap.
        // Defer building coverage until a different transfer joins this run.
        bool same_image = covered && first.image;
        std::size_t j = i + 1;
        while (j < g_pre.size() && g_pre[j].clut == clut) {
            bool overlap = false;
            if (clut) {
                // WGSL reconstructs a run by walking its preceding loads.
                // A rebound to an older latch starts a different chain.
                if (g_pre[j - 1].rec[1] != g_pre[j].rec[0]) break;
            } else {
                const PreOp &op = g_pre[j];
                same_image = same_image && op.rect_unaliased && op.image == first.image;
                if (same_image) {
                    ++j;
                    continue;
                }
                covered = covered && op.rect_unaliased && first.rec[0] == op.rec[0] &&
                    first.rec[1] == op.rec[1] && first.rec[2] == op.rec[2];
                if (covered && j - i >= kCoverageFrom && !coverage_initialized) {
                    coverage_initialized = true;
                    coverage.clear();
                    for (std::size_t k = i; k < j; ++k) coverage.add(g_pre[k]);
                }
                const bool separate = covered && j - i >= kCoverageFrom && coverage.add(op);
                if (!separate)
                    for (std::size_t k = i; k < j && !overlap; ++k) overlap = uploads_overlap(g_pre[k], op);
            }
            if (overlap) break;
            ++j;
        }
        const std::uint32_t count = static_cast<std::uint32_t>(j - i);
        std::uint32_t *records = g_arena.grow(count * 12u);
        const std::uint32_t offset = static_cast<std::uint32_t>(records - g_arena.data());
        std::uint32_t total = 0;
        for (std::size_t k = i; k < j; ++k) {
            std::memcpy(records + (k - i) * 12, g_pre[k].rec, sizeof g_pre[k].rec);
            if (!clut) {
                records[(k - i) * 12 + 11] = total;
                total += g_pre[k].rec[7];
            }
        }

        if (clut) g_commands.push_back({kLoadClut, (count + 15) / 16, 1, push_params({offset, count})});  // one workgroup per 16 palette loads (CLUT_CHUNK in source_memory.wgsl)
        else {
            if (count == 1 && first.authored_scratch) {
                auto &plan=g_rgb24_scratch_plan;
                if (plan.serial!=g_serial) { plan.serial=g_serial; plan.count=0; }
                if (plan.count<plan.uploads.size()) plan.uploads[plan.count]=static_cast<unsigned>(g_commands.size());
                ++plan.count;
            }
            dispatch_linear(kUpload, total, push_params({offset, count, total}));
        }
        if (g_pc_scene && !clut) {
            // This group has disjoint writes. Mirror admitted color edits at
            // its boundary, before either the next draw or a scene seal.
            hw::scene_position(static_cast<std::uint32_t>(g_commands.size()));
            hw::scene_begin_uploads();
            for (std::size_t k = i; k < j; ++k) {
                const auto &write = g_pre[k];
                // region() includes the texture base even for a transfer
                // starting many rows past it. Use the unaliased write pages
                // to distinguish base 0 + Y=448 from a write to bank A.
                if (write.rect_unaliased)
                    fmv_written(pages(write.rec[0],write.rec[1],write.rec[2],write.x0,write.y0,write.x1,write.y1));
                else fmv_written({0,kMemorySize});
                hw::scene_writer(g_pre[k].range.lo, g_pre[k].range.hi, g_pre[k].rec[2], g_pre[k].rec,
                    [](const std::initializer_list<std::uint32_t> &p) { return push_params(p) * kParamStride; },
                    hw::SceneUploadOrigin::host_bytes);
            }
            hw::scene_end_uploads();
        }

        i = j;
    }
    g_pre.clear();
    g_pre_has_upload = false;
}

void emit_all() {
    emit_pre();
    flush_batch();
}

void queue_pre(const PreOp &op) {
    g_why = op.clut ? kWhyClut : kWhyUpload;
    if (!op.clut && !g_batch.scene_only.empty()) emit_all();
    if ((!op.clut && !op.rect_unaliased) || op.range.hi > kMemorySize || batch_conflict(op.range, op.clut)) emit_all();
    if (op.clut && !clut_batch_reference() && !g_batch.prims.empty()) g_batch.across_clut = true;
    g_why = kWhyFlush;
    // An upload can move before the still-open native Draw. Remember that
    // conflict even after emit_pre drains the queue or for identical bytes.
    if (g_batch.fringe_proof && fringe_pre_overlap(*g_batch.fringe_proof,op)) g_batch.fringe.refused = true;
    g_pre.push_back(op);
    g_pre_has_upload |= !op.clut;
}

// Encoded after the compute passes, before this encoder is finished/submitted.
// Only handles/values are used here: the post job owns the recorded encoder,
// never a pointer to the caller's temporary copy description.
struct ReadbackCopy {
    WGPUBuffer source = nullptr, target = nullptr;
    std::uint64_t offset = 0, bytes = 0;
    void encode(WGPUCommandEncoder enc) const {
        if (!source) return;
        wt::Scope s(wt::kCopy);
        wgpuCommandEncoderCopyBufferToBuffer(enc, source, offset, target, 0, bytes);
    }
};
void submit(WGPUTextureView present_view = nullptr, std::uint64_t present_frame = 0, ReadbackCopy readback = {});

std::atomic<std::uint64_t> g_whole_upload_hits{}, g_whole_upload_fills{}, g_whole_upload_fallbacks{};
// Count the final FMV draw decision, not the earlier acceptance of a decoded frame.
std::atomic<std::uint64_t> g_fmv_native_draws{};

std::uint64_t queue_upload(const std::uint8_t *bytes, std::size_t size, std::uint32_t lead_bits,
                           bool prefer_resident = false) {
    Image &im = g_image;
    const std::uint64_t bits = static_cast<std::uint64_t>(size) * 8;
    if (bits <= lead_bits) return 0;
    const std::uint32_t pixels = static_cast<std::uint32_t>(std::min<std::uint64_t>((bits - lead_bits) / im.bpp, im.total - im.done));
    if (!pixels) return 0;
    const std::uint64_t used = lead_bits + static_cast<std::uint64_t>(pixels) * im.bpp;
    PreOp op;
    const auto n = static_cast<std::size_t>((used + 7) / 8);
    std::uint32_t offset = 0, source = 0;
    g_cache_entry = nullptr;
    if (n >= kCacheMinBytes) {
        const std::uint64_t key = content_key(bytes, n);
        bool cached = cache_find(key, bytes, n, offset);
        const bool reused = cached;
        const auto image_pages=pages(im.dbp,im.dbw,im.dpsm,int(im.dsax),int(im.dsay),
            int(im.dsax+im.rrw-1),int(im.dsay+(im.total-1)/im.rrw));
        const bool resource_image=g_pc_scene && !im.authored_scratch &&
            image_pages.lo<image_pages.hi && image_pages.hi<=kMemorySize && !rendered(image_pages);
        if (!cached && (prefer_resident || resource_image || ++g_cache_seen[key] >= 2)) {
            cached = cache_insert(key, bytes, n, offset);
            // The ring cannot evict its oldest entry while the pending submit reads it. A texture drawn every frame
            // is read again before the next insert, so without a submit here the cache would take nothing new
            // once it wraps, and every upload from then on goes through the per-submit buffer.
            if (!prefer_resident && !cached && !g_cache_ring.empty() && g_cache_ring.front().used == g_serial) {
                emit_all();
                submit(nullptr);
                cached = cache_insert(key, bytes, n, offset);
            }
        }
        if (cached) source = 0x80000000u;
        if (prefer_resident) {
            auto &counter = reused ? g_whole_upload_hits : cached ? g_whole_upload_fills : g_whole_upload_fallbacks;
            counter.fetch_add(1, std::memory_order_relaxed);
        }
        if (g_cache_seen.size() > 65536) g_cache_seen.clear();
    }
    if (!source) offset = arena_append(bytes, n);
    const std::uint32_t rec[11] = {im.dbp, im.dbw, im.dpsm, im.dsax, im.dsay, im.rrw, im.done, pixels, offset, lead_bits, im.bpp | source};
    std::memcpy(op.rec, rec, sizeof rec);
    const std::uint32_t first = im.done / im.rrw, last = (im.done + pixels - 1) / im.rrw;
    op.range = region(im.dbp, im.dbw, im.dpsm, static_cast<int>(im.dsax), static_cast<int>(im.dsay + first), static_cast<int>(im.dsax + im.rrw - 1),
                      static_cast<int>(im.dsay + last));
    op.x0 = im.dsax;
    op.x1 = im.dsax + im.rrw - 1;
    op.y0 = im.dsay + first;
    op.y1 = im.dsay + last;
    op.image = im.id;
    op.authored_scratch = im.authored_scratch;
    std::uint32_t pw, ph;
    page_size(im.dpsm, pw, ph);
    const std::uint32_t pitch = std::max(1u, im.dbw * 64 / pw) * pw;
    const bool coordinates_unaliased = op.x1 < std::min(pitch, 2048u) && op.y1 < 2048u;
    op.rect_unaliased = op.range.hi <= kMemorySize && coordinates_unaliased;
    // A physical wrap still maps each source texel to a distinct destination
    // when this bounded rectangle spans at most one VRAM revolution. It can
    // therefore certify CPU texture bytes. Dispatch grouping needs the stricter
    // no-wrap predicate above: different rectangles may still alias each other.
    const bool shadow_unaliased = coordinates_unaliased && op.range.hi - op.range.lo <= kMemorySize;
    // The byte-checked payload already has a resident destination. Repeating
    // that exact write cannot dirty its decoded image. Use the existing
    // destination write sequence, not a pixel hash, as the ownership test.
    // Partial, masked and full images are safe only at the identical offset
    // and format and while every enclosing physical page is unchanged.
    auto *resident=source ? g_cache_entry : nullptr;
    const std::array<std::uint32_t,10> destination{
        rec[0],rec[1],rec[2],rec[3],rec[4],rec[5],rec[6],rec[7],rec[9],rec[10]&0x7fffffffu};
    hd_bind_sources();
    if (resident && g_pc_scene && !im.authored_scratch && op.rect_unaliased &&
        resident->written_after && resident->written_after<=g_id.seq && resident->destination==destination &&
        resident->hd_lifetime==g_hd.palette_lifetime() && resident->battle_lifetime==g_battle_probe.palette_lifetime()) {
        if (batch_conflict(op.range,false)) emit_all();
        bool unchanged=!rendered(op.range);
        hw::texture_import::Pages written;
        hw::texture_import::write_upload(written,op.rec,pw,ph);
        unchanged=unchanged && (!hw::has_dirty_surfaces() || !hw::dirty_surfaces_touch(written));
        for (auto page=op.range.lo>>13;unchanged && page<=(op.range.hi-1)>>13;++page)
            unchanged=g_id.touched[page]<=resident->written_after;
        if (unchanged) { im.done+=pixels; return used; }
    }
    queue_pre(op);
    if (hd_tracking()) {
        const auto uploaded = std::span<const std::uint8_t>(bytes, n);
        if (!shadow_unaliased) {
            // A single GPU dispatch can alias itself; the CPU loop's last value
            // is not authoritative for either texture witness, with or without a
            // native scene. Invalidate only its possible physical write bitplanes.
            for_each_copy_write_range(im.dbp,im.dbw,im.dpsm,int(op.x0),int(op.y0&2047u),
                int(op.x1-op.x0+1),int(op.y1-op.y0+1),[&](const Range &r) {
                    const auto mask=fringe_transfer_mask(im.dpsm);
                    g_hd.invalidate(r.lo,r.hi,mask);
                    g_battle_probe.invalidate(r.lo,r.hi,mask);
                });
        } else {
            g_hd.upload(op.rec, uploaded);
            if (g_battle_probe.tracking()) g_battle_probe.upload(op.rec, uploaded);
        }
    }
    if (g_source_identity) id_upload(op.rec, source ? mix64(g_cache_uid, 0xCAC4Eull) : n < kCacheMinBytes ? bytes_id(bytes, n) : fresh_id());  // after queue_pre flushed readers of the old bytes
    if (resident && op.rect_unaliased) {
        resident->destination=destination;
        resident->written_after=g_id.seq;
        resident->hd_lifetime=g_hd.palette_lifetime();
        resident->battle_lifetime=g_battle_probe.palette_lifetime();
    }
    im.done += pixels;
    return used;
}

void finish_image_if_done() {
    Image &im = g_image;
    if (im.done < im.total) return;
    im.active = false;
    im.pending.clear();
    scene_rgb_completed_image(im);
    const std::uint32_t psm = im.dpsm;
    if (psm != PSMCT32 && psm != PSMCT16 && psm != PSMCT16S && psm != PSMT8 && psm != PSMT4 && psm != PSMZ32 && psm != PSMZ16 && psm != PSMZ16S) return;
    // every page the upload touches, even in part: a texture sheet smaller than a page (Urban Reign's 128 x 64 4-bit button icons, put
    // where the fights draw their glow) must not be read as an upscaled picture (kUpscaledSource)
    const std::uint32_t rows = im.rrw ? im.total / im.rrw : 0;
    if (!rows) return;
    std::uint32_t format[5];
    fmt_words(psm, im.dbp, im.dbw, format);
    // Clear only physical pages containing uploaded cells. Expanding an
    // unaligned logical page would also erase provenance of untouched nearby
    // render targets. Transfer coordinates wrap independently at 2048.
    for (std::uint32_t row = 0; row < rows;) {
        const auto y = (im.dsay + row) & 2047u, height = std::min(rows - row, 2048u - y);
        for (std::uint32_t col = 0; col < im.rrw;) {
            const auto x = (im.dsax + col) & 2047u, width = std::min(im.rrw - col, 2048u - x);
            for_cells(format, x, y, x + width - 1, y + height - 1,
                      [](std::uint32_t block, auto, auto, auto, auto) { g_rendered[block >> 5] = false; });
            col += width;
        }
        row += height;
    }
}

void flush_image() {
    Image &im = g_image;
    if (!im.active || im.pending.empty()) return;
    const std::uint64_t used = queue_upload(im.pending.data(), im.pending.size(), im.lead_bits);
    if (!used) return;
    im.pending.erase(im.pending.begin(), im.pending.begin() + static_cast<std::ptrdiff_t>(used / 8));
    im.lead_bits = static_cast<std::uint32_t>(used % 8);
    finish_image_if_done();
}

void flush_all() {
    flush_image();
    emit_all();
}

// Engine-backed RGB24 writes belong to the same command order as resource
// consumers. The source transaction owns admission and VRAM/scene stamps;
// this queue only retains prepared jobs at the acknowledged render frontier.
using Rgb24Compositor = ::at1::wgpu_scene::RGB24Compositor;
struct OrderedRgb24 {
    Rgb24Compositor painter;
    struct BandMap {
        hw::SceneColorTarget target{};
        unsigned width{}, height{};
        WGPUBuffer buffer{};
        ~BandMap() { reset(); }
        void reset() {
            if (buffer) wgpuBufferRelease(std::exchange(buffer,nullptr));
        }
    } band_maps[2];
    unsigned next_band_map{};

    WGPUBuffer band_map(hw::SceneColorTarget target, unsigned w, unsigned h) {
        // This describes the immutable scale-1 address permutation, never
        // the current framebuffer contents, layout epoch or scene lease.
        if (!g_device || g_scale!=1 || target.psm!=PSMCT24 || !w || !h || w>2048 || h>448) return {};
        for (const auto &cached:band_maps)
            if (cached.buffer && cached.target==target && cached.width==w && cached.height==h) return cached.buffer;
        auto bd=WGPU_BUFFER_DESCRIPTOR_INIT;
        bd.size=std::size_t(w)*h*sizeof(std::uint32_t);
        bd.usage=WGPUBufferUsage_Storage;
        bd.mappedAtCreation=true;
        const auto buffer=wgpuDeviceCreateBuffer(g_device,&bd);
        if (!buffer) return {};
        auto *addresses=static_cast<std::uint32_t *>(wgpuBufferGetMappedRange(buffer,0,bd.size));
        if (!addresses) { wgpuBufferRelease(buffer); return {}; }
        for (unsigned y=0; y<h; ++y) for (unsigned x=0; x<w; ++x)
            addresses[std::size_t(y)*w+x]=address32(target.bp,target.bw,x,y)/4;
        wgpuBufferUnmap(buffer);
        // Encoded jobs retain bindings, so retiring the cache reference does
        // not change an already admitted publication.
        auto &cached=band_maps[next_band_map++ % std::size(band_maps)];
        cached.reset();
        cached.target=target; cached.width=w; cached.height=h; cached.buffer=buffer;
        return buffer;
    }

    void reset_device() {
        for (auto &map:band_maps) map.reset();
        next_band_map=0;
        painter.reset();
    }
    struct Item { std::size_t before{}; std::unique_ptr<Rgb24Compositor::Recording> job; };
    std::array<Item,4> items;
    std::size_t size{};

    struct BandFrontier {
        hw::SceneColorTarget owner;
        hw::SceneAttachment scene;
        WGPUBuffer packed{};
        std::uint64_t serial{}, layout{};
        std::uint32_t command{};
    };

    // Capture after materializing the prefix, requiring the color owner
    // from the authenticated incoming draw rather than guessing by its size.
    BandFrontier band_frontier(hw::SceneColorTarget owner) const {
        if (g_mode!=Mode::primary || g_scale!=1 || !g_pc_scene || !g_vram ||
            g_device_lost.load(std::memory_order_acquire) ||
            g_commands.size()>UINT32_MAX) return {};
        const auto scene=hw::scene_attachment_for_color(owner);
        if (!scene.generation) return {};
        return {owner,scene,g_vram,g_serial,authored_scene::layout.load(std::memory_order_acquire),
                static_cast<std::uint32_t>(g_commands.size())};
    }

    bool append_band(const BandFrontier &expected,std::unique_ptr<Rgb24Compositor::BandPublication> work,const Range &written) const try {
        const auto current=band_frontier(expected.owner);
        if (!work || !current.scene.generation || expected.scene.generation!=current.scene.generation ||
            expected.scene.color!=current.scene.color || expected.scene.depth!=current.scene.depth ||
            expected.scene.width!=current.scene.width || expected.scene.height!=current.scene.height ||
            expected.scene.x_scale!=current.scene.x_scale ||
            expected.scene.logical_w!=current.scene.logical_w || expected.scene.logical_h!=current.scene.logical_h ||
            expected.packed!=current.packed || expected.serial!=current.serial || expected.layout!=current.layout ||
            expected.command!=current.command || !painter.band_ready(*work,current.packed,current.scene.color)) return false;
        struct PackedBand {
            std::unique_ptr<Rgb24Compositor::BandPublication> job;
            hw::texture_import::Pages pages;
        };
        hw::texture_import::Pages pages;
        for(auto p=written.lo/8192;p<(written.hi+8191)/8192;++p)
            pages.set(p&511u);
        auto owned=std::make_shared<PackedBand>(PackedBand{std::move(work),pages});
        hw::scene_position(current.command);
        // Numeric command index alone cannot order operations within a
        // frontier. Inserting both writes into this tape avoids even a
        // same-index native read overtaking the packed publication.
        return hw::scene_append(current.scene.generation,std::move(owned),[](WGPUCommandEncoder enc,
            std::span<const void *const> jobs) noexcept {
            for (const auto *job : jobs) {
                const auto &band=*static_cast<const PackedBand *>(job);
                if (!Rgb24Compositor::record_committed_band(enc,*band.job)) {
                    std::fputs("[gpu] committed native RGB24 band failed to encode\n",stderr);
                    std::abort();
                }
                hw::source_memory_written(band.pages);
            }
        },hw::SceneDepthAccess::read_only);
    } catch (const std::bad_alloc &) { return false; }

    bool append(std::unique_ptr<Rgb24Compositor::Recording> work) {
        const auto before=g_commands.size();
        // Those observers replay only the original raster tape. The source
        // must leave it intact if they own this frame.
        if (!work || size == items.size() ||
            (size && before < items[size-1].before)) return false;
        items[size++]={before,std::move(work)};
        return true;
    }

    void encode(WGPUComputePassEncoder pass, std::size_t before, std::size_t &cursor) {
        while (cursor<size && items[cursor].before==before) {
            auto &item=items[cursor++];
            if (!painter.record_in_pass(pass,*item.job)) {
                std::fputs("[gpu] committed native RGB24 work lost its renderer epoch\n",stderr);
                std::abort();
            }
            item.job.reset(); // the pass owns the recorded bindings and buffers
        }
    }
} g_ordered_rgb24;

// One completed native_sample0 raw page. Render-owner only; neither scratch,
// staging handles nor the CPU GS mirror are certificates. The ordered encoder's
// physical-page revisions cover packed writes; dirty native planes refuse reuse
// until their export receives the same revision. Unrelated work preserves bytes.
constexpr std::uint32_t kDownloadPageBytes = 8192;
struct PageKey {
    std::uint64_t lifecycle = 0, resource = 0, epoch = 0, revision = 0;
    std::uint32_t scale = 0, offset = 0, bytes = 0;
    WGPUBuffer vram = nullptr;
    bool operator==(const PageKey &) const = default;
};
struct DownloadPage {
    std::uint64_t lifecycle = 1, resource = 1, observed_epoch = 0;
    bool valid = false, exhausted = false;
    PageKey key;
    std::array<std::uint8_t, kDownloadPageBytes> bytes{};
    std::thread::id owner;
} g_download_page;

// Immutable bank snapshot for the explicitly owned CT24 capture source.
// The render owner packs each 768-byte tile before the next bank request.
constexpr std::uint32_t kNativeCaptureBankBytes = 140 * kDownloadPageBytes;
struct NativeCaptureBank {
    PageKey key;
    std::unique_ptr<std::uint8_t[]> bytes;
    bool valid{};
    std::atomic<std::uint64_t> maps{}, pages{};
} g_native_capture_bank;

bool page_cache_enabled() {
    static const bool enabled = [] {
        const char *v = std::getenv("PS2_READBACK_PAGE_CACHE");
        if (!v || std::strcmp(v, "1") == 0) return true;
        if (std::strcmp(v, "0") != 0)
            std::fprintf(stderr, "[gpu] invalid PS2_READBACK_PAGE_CACHE: expected 0 or 1; disabled\n");
        return false;
    }();
    return enabled;
}
void page_cache_advance(std::uint64_t &value) {
    g_download_page.valid = false;
    g_native_capture_bank.valid = false;
    // Never wrap any identity, including a ticket's captured revision. Exhaustion
    // permanently refuses reuse for this process rather than introducing ABA.
    if (value == std::numeric_limits<std::uint64_t>::max()) g_download_page.exhausted = true;
    else ++value;
}
void page_cache_resource_changed() { page_cache_advance(g_download_page.resource); }
hw::texture_import::Pages readback_pages(std::uint32_t offset, std::uint32_t bytes) {
    hw::texture_import::Pages pages;
    const auto end = std::min<std::uint64_t>(std::uint64_t(offset) + bytes, kMemorySize);
    for (auto page = offset / kDownloadPageBytes; std::uint64_t(page) * kDownloadPageBytes < end; ++page)
        pages.set(page);
    return pages;
}
PageKey page_key(std::uint32_t offset, std::uint32_t bytes = kDownloadPageBytes) {
    const auto epoch = hw::texture_import::epoch;
    // The texture owner restarts page serials in a new epoch. Refuse reuse
    // permanently if even that epoch wraps, just as for lifecycle identities.
    if (epoch < g_download_page.observed_epoch) {
        g_download_page.exhausted = true;
        g_download_page.valid = g_native_capture_bank.valid = false;
    }
    g_download_page.observed_epoch = epoch;
    return {g_download_page.lifecycle, g_download_page.resource, epoch,
            hw::texture_import::versions.revision(readback_pages(offset, bytes)),
            g_scale, offset, bytes, g_vram};
}
bool page_key_current(const PageKey &key) {
    return key == page_key(key.offset, key.bytes) && !g_download_page.exhausted &&
        !hw::dirty_surfaces_touch(readback_pages(key.offset, key.bytes));
}
bool readback_page_scope(std::uint32_t offset, std::uint32_t bytes) {
    return !g_download_page.exhausted &&
        g_download_page.owner == std::this_thread::get_id() &&
        g_mode == Mode::primary && g_device && g_queue && g_vram && g_scratch &&
        !g_device_lost.load(std::memory_order_acquire) && g_scale >= 1 &&
        bytes == kDownloadPageBytes && offset % kDownloadPageBytes == 0 &&
        static_cast<std::uint64_t>(offset) + bytes <= kMemorySize;
}
bool page_cache_scope(std::uint32_t offset, std::uint32_t bytes) {
    return page_cache_enabled() && readback_page_scope(offset, bytes);
}
bool page_cache_empty_work() {
    return !hw::scene_pending() && g_commands.empty() && g_pre.empty() && g_batch.prims.empty() &&
        g_image.pending.empty() && !g_image.lead_bits &&
        !post::g_blit_pending;
}
bool page_cache_lookup(std::uint32_t offset, std::uint32_t bytes, rb::Token profile) {
    if (!page_cache_scope(offset, bytes) || !page_cache_empty_work()) {
        rb::add(profile, rb::page_cache_refused);
        return false;
    }
    if (!g_download_page.valid || g_download_page.key.offset != offset ||
        !page_key_current(g_download_page.key)) {
        rb::add(profile, rb::page_cache_miss);
        return false;
    }
    return true;
}
void page_cache_promote(const PageKey &key, const void *bytes, rb::Token profile) {
    if (!page_cache_scope(key.offset, key.bytes) || !page_key_current(key)) return;
    std::memcpy(g_download_page.bytes.data(), bytes, kDownloadPageBytes);
    g_download_page.key = key;
    g_download_page.valid = true;
    rb::add(profile, rb::page_cache_insert);
}

void on_error(WGPUDevice const *, WGPUErrorType type, WGPUStringView message, void *, void *) {
    const auto bytes = message.data ? (message.length == WGPU_STRLEN ? std::strlen(message.data) : message.length) : 0;
    ::ps2::terminal_log::report("[gpu] fatal error %d: %.*s\n", static_cast<int>(type), static_cast<int>(std::min<std::size_t>(bytes, 2048)), message.data ? message.data : "");
    // The native callback can run during a queue call while the game/submit
    // threads still own their data. Neither re-enter the renderer nor run
    // process-wide atexit/destructors on those live owners.
    std::fflush(stderr);
    std::_Exit(EXIT_FAILURE);
}

void pump() {
    if (g_device) wgpuDevicePoll(g_device, true, nullptr);
    else wgpuInstanceProcessEvents(g_instance);
}

void wait_until(const bool &flag) {
    while (!flag) pump();
}

void query_mapped(WGPUMapAsyncStatus status, WGPUStringView, void *, void *) {
    if (status == WGPUMapAsyncStatus_Success) g_query_ready = true;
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
    std::array<WGPUSubmissionIndex, max_limit> fences{};
    WGPUSubmissionIndex last{}, completed{}, seal_index{};
    std::uint64_t epoch{}, seal_frame{};
    host_presentation::Clock::time_point seal_produced{};
    unsigned size = 0, next = 0;
    std::atomic<std::uint64_t> waits{0}, partial_retirements{0}, unobserved{0};

    // A callback belongs to the exact queue prefix registered immediately
    // after its submit. It publishes only a verdict, never ring state: the
    // render/post owner that acquired the CPU handoff retires the credits.
    // Indexed fallback can complete a fence before its callback is delivered.
    // Keep those records until the callback itself returns (also on rebind),
    // with a bounded observer pool and no per-submit allocations or wakeups.
    enum class Verdict : std::uint8_t { free, waiting, success, failed };
    struct Receipt {
        std::atomic<Verdict> verdict{Verdict::free};
        std::uint64_t epoch{};
        WGPUSubmissionIndex fence{};
    };
    std::array<Receipt, 4 * max_limit> receipts{};

    void bind_queue() {
        ++epoch;
        size=next=0;
        last=completed=seal_index=seal_frame=0;
        seal_produced={};
    }

    void retire_through(WGPUSubmissionIndex index) {
        // A successful completion for this queue also completes its prefix.
        if (index<=completed || index>last) return;
        completed=index;
        while (size && fences[(next+max_limit-size)%max_limit]<=completed) --size;
    }

    void collect() {
        auto done=completed;
        for (auto &receipt:receipts) {
            const auto verdict=receipt.verdict.load(std::memory_order_acquire);
            if (verdict!=Verdict::success && verdict!=Verdict::failed) continue;
            if (verdict==Verdict::success && receipt.epoch==epoch)
                done=std::max(done,receipt.fence);
            receipt.verdict.store(Verdict::free,std::memory_order_relaxed);
        }
        // A callback failure never releases a credit. Terminal device loss
        // keeps its existing owner; recoverable/abandoned callbacks fall back
        // to the same indexed wait that was used before this observer.
        if (done>completed && done<last) partial_retirements.fetch_add(1,std::memory_order_relaxed);
        retire_through(done);
    }

    void watch(WGPUSubmissionIndex fence) {
        for (auto &receipt:receipts) {
            if (receipt.verdict.load(std::memory_order_relaxed)!=Verdict::free) continue;
            receipt.epoch=epoch;
            receipt.fence=fence;
            receipt.verdict.store(Verdict::waiting,std::memory_order_relaxed);
            WGPUQueueWorkDoneCallbackInfo cb=WGPU_QUEUE_WORK_DONE_CALLBACK_INFO_INIT;
            cb.mode=WGPUCallbackMode_AllowProcessEvents;
            cb.userdata1=&receipt;
            cb.callback=[](WGPUQueueWorkDoneStatus status,WGPUStringView,void *data,void *) {
                static_cast<Receipt *>(data)->verdict.store(
                    status==WGPUQueueWorkDoneStatus_Success ? Verdict::success : Verdict::failed,
                    std::memory_order_release);
            };
            wgpuQueueOnSubmittedWorkDone(g_queue,cb);
            return;
        }
        unobserved.fetch_add(1,std::memory_order_relaxed);
    }

    void admit(const char *route = "gpu", std::uint64_t frame = 0) {
        require_live_device();
        // A source-bound capture can allocate a full drawable readback.
        // Keep less overlapping work from attach until its exact capture(s)
        // retire. This is independent of the driver's swapchain image hint.
        const unsigned budget = g_present_capture.armed() ? capture_limit : limit();
        if (size>=budget) {
            collect();
            // AllowProcessEvents receipts may still be pending delivery even
            // after the GPU completed a prefix. Process them without waiting
            // before deciding that the oldest indexed fence must block.
            if (size>=budget) poll();
        }
        while (size >= budget) {
            const LiveStep step{LiveStep::fence, route, frame, 0, size};
            const auto oldest = fences[(next + max_limit - size) % max_limit];
            // 'false' means other work is still queued, not that this
            // particular blocking wait failed.
            const bool empty = wgpuDevicePoll(g_device, true, &oldest);
            require_live_device();
            retire_through(empty ? last : oldest);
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

    WGPUSubmissionIndex submit(WGPUCommandBuffer cmd, const char *route = "gpu", std::uint64_t frame = 0,
                              std::uint64_t commands = 0, std::uint64_t motion_seal = 0) {
        return submit(std::span(&cmd,1),route,frame,commands,motion_seal);
    }
    WGPUSubmissionIndex submit(std::span<const WGPUCommandBuffer> batch, const char *route, std::uint64_t frame,
                              std::uint64_t commands = 0, std::uint64_t motion_seal = 0) {
        // Pinned wgpu-native aborts inside either submit API on queue-submit
        // errors. Do not try to catch/retry after commands may have run.
        const LiveStep step{LiveStep::queue, route, frame, commands, size};
        const auto fence = wgpuQueueSubmitForIndex(g_queue,batch.size(),batch.data());
        require_live_device(); // a returned submit may have reported terminal loss via its callback
        last=fence;
        if (motion_seal) { seal_frame=motion_seal; seal_index=fence; seal_produced=host_presentation::Clock::now(); }
        fences[next] = fence;
        next = (next + 1) % max_limit;
        ++size;
        collect();
        watch(fence); // no subsequent queue producer can run before this registration
        return fence;
    }
    void poll() {
        const bool empty = wgpuDevicePoll(g_device, false, nullptr);
        require_live_device();
        collect();
        if (empty) retire_through(last);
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
        g_live_submissions.poll(); // worker diagnostics stay in rb::post_poll_ns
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
        WGPUQueueWorkDoneCallbackInfo cb=WGPU_QUEUE_WORK_DONE_CALLBACK_INFO_INIT;
        cb.mode=WGPUCallbackMode_AllowProcessEvents;
        cb.userdata1=&token;
        cb.callback=[](WGPUQueueWorkDoneStatus status,WGPUStringView,void *data,void *) {
            const auto owner=static_cast<std::atomic<std::uint64_t> *>(data)->exchange(0);
            hse::raster_submit_status(owner,Stage::submitted,
                status==WGPUQueueWorkDoneStatus_Success?Stage::completed:Stage::failed);
        };
        wgpuQueueOnSubmittedWorkDone(g_queue,cb);
        return;
    }
    hse::raster_submit_status(serial,Stage::submitted,Stage::unobserved);
}

namespace post {

// Both submit owners serialize through drain(). Reuse only the exact uniform
// already queued for this buffer; compute-only submissions never consume it.
void write_picture_uniform(const std::uint32_t (&words)[8], bool worker) {
    if (g_blit_valid && std::memcmp(g_blit_written, words, sizeof words) == 0) return;
    if (worker) wgpuQueueWriteBuffer(g_queue, g_blit_params, 0, words, sizeof words);
    else wt::write(g_queue, g_blit_params, 0, words, sizeof words);
    std::memcpy(g_blit_written, words, sizeof words);
    g_blit_valid = true;
}

// Ordered uploads, encoder finish and submit, optional timestamp map, and
// present/release. Deliver opportunistic GPU receipts before CPU handoff;
// for a surface job they are not a dependency of the actual present.
void run(Job &j) {
    if (std::exchange(j.finish_prefix_only,false)) {
        // The render owner still owns the queue throughout this task.
        // No staging write, source seal, submit, present or ACK belongs here.
        require_live_device();
        const auto start=std::chrono::steady_clock::now();
        const LiveStep step{LiveStep::finish,j.trace_route,j.trace_frame,j.trace_commands,0};
        j.finished_prefix=wgpuCommandEncoderFinish(j.enc,nullptr);
        j.prefix_finish_wall=std::chrono::steady_clock::now()-start;
        wgpuCommandEncoderRelease(std::exchange(j.enc,nullptr));
        g_state->ns+=static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(j.prefix_finish_wall).count());
        ++g_state->jobs;
        return;
    }
    const auto profile = j.readback_profile;
    rb::Scope job_time(profile, rb::post_job_ns);
    require_live_device();
    const auto from = std::chrono::steady_clock::now();
    // This worker owns the indexed queue until submit/present completes.
    // Prefixes have already been published by the render owner; CPU prep of
    // the next source may run while this exact final buffer waits for credit.
    if (std::exchange(j.admit_final_credit,false))
        g_live_submissions.admit(j.trace_route,j.trace_frame);
    const auto writes_from = rb::clock_ns(profile);
    if (j.blit) write_picture_uniform(j.blit_words, true);
    j.blit = false;
    if (j.writes) {
        upload_arena(j.arena,j.resident_transfers,[&](auto offset,auto *bytes,auto size){
            wgpuQueueWriteBuffer(g_queue,j.data,offset,bytes,size);
        });
        wgpuQueueWriteBuffer(g_queue, j.params, 0, j.records.data(), j.records.size() * kParamStride);
    }
    rb::elapsed(profile, rb::post_writes_ns, writes_from);
    const auto finish_from = rb::clock_ns(profile);
    const auto frontier_begin = j.frontier_frame ? tail_trace::Clock::now() : tail_trace::Clock::time_point{};
    auto cmd=std::exchange(j.finished_suffix,nullptr);
    if (!cmd) {
        const LiveStep step{LiveStep::finish, j.trace_route, j.trace_frame, j.trace_commands, g_live_submissions.size};
        cmd=wgpuCommandEncoderFinish(j.enc,nullptr);
    }
    require_live_device();
    const auto frontier_queue = j.frontier_frame ? tail_trace::Clock::now() : tail_trace::Clock::time_point{};
    g_live_submissions.submit(cmd, j.trace_route, j.trace_frame, j.trace_commands, j.motion_seal);
    const auto frontier_end = j.frontier_frame ? tail_trace::Clock::now() : tail_trace::Clock::time_point{};
    j.motion_seal=0;
    hse_submitted(j.hse_submission);
    j.hse_submission=0;
    rb::add(profile, rb::queue_submit);
    wgpuCommandBufferRelease(cmd);
    if (j.enc) wgpuCommandEncoderRelease(j.enc);
    rb::elapsed(profile, rb::finish_submit_ns, finish_from);
    if (j.measure) {
        WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
        cb.mode = WGPUCallbackMode_AllowProcessEvents;
        cb.callback = query_mapped;
        wgpuBufferMapAsync(g_query_read, WGPUMapMode_Read, 0, 16, cb);
    }
    if (!j.view) {
        rb::Scope polling(profile, rb::post_poll_ns);
        g_live_submissions.poll();
    }
    if (j.view) {
        source_ledger.record("surface-post",j.present_frame,j.trace_frame);
        require_live_device();
        WGPUStatus status;
        {
            const LiveStep step{LiveStep::present, j.trace_route, j.trace_frame, 0, g_live_submissions.size};
            status = wgpuSurfacePresent(g_surface);
        }
        require_presented(status, j.trace_route, j.present_frame);
        acknowledge_present(j.present_frame,true,j.window_receipts,j.source_viewport_matches,j.side_balloon,j.pointer_geometry);
        if (g_present_capture.pending()) g_present_capture.complete(g_device, true);
        wgpuTextureViewRelease(j.view);
        wgpuTextureRelease(j.texture);
        rb::Scope polling(profile, rb::post_poll_ns);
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

WGPUBuffer make_buffer(std::uint64_t size, WGPUBufferUsage usage) {
    if (size > g_video_limits.maxBufferSize || ((usage & WGPUBufferUsage_Storage) && size > g_video_limits.maxStorageBufferBindingSize)) {
        std::fprintf(stderr, "[video] buffer %llu bytes exceeds device bounds (storage %llu, buffer %llu); reduce output resolution or workload\n",
                     static_cast<unsigned long long>(size), static_cast<unsigned long long>(g_video_limits.maxStorageBufferBindingSize),
                     static_cast<unsigned long long>(g_video_limits.maxBufferSize));
        initialization_failure("GPU buffer exceeds device limits; reduce the output resolution");
    }
    WGPUBufferDescriptor d = WGPU_BUFFER_DESCRIPTOR_INIT;
    d.size = size;
    d.usage = usage;
    WGPUBuffer buffer = wgpuDeviceCreateBuffer(g_device, &d);
    if (!buffer) {
        std::fprintf(stderr, "[video] GPU buffer allocation failed (%llu bytes); reduce output resolution\n", static_cast<unsigned long long>(size));
        initialization_failure("GPU buffer allocation failed; reduce the output resolution");
    }
    return buffer;
}

WGPUBindGroup make_group(WGPUBuffer params, WGPUBuffer data, WGPUBuffer scratch = nullptr) {
    WGPUBindGroupEntry e[7] = {};
    WGPUBuffer buffers[7] = {g_vram, g_tables, params, data, g_clut, scratch ? scratch : g_scratch, g_cache};
    for (int i = 0; i < 7; ++i) {
        e[i] = WGPU_BIND_GROUP_ENTRY_INIT;
        e[i].binding = static_cast<std::uint32_t>(i);
        e[i].buffer = buffers[i];
        e[i].size = i == 2 ? kParamStride : WGPU_WHOLE_SIZE;
    }
    WGPUBindGroupDescriptor d = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    d.layout = g_layout;
    d.entryCount = 7;
    d.entries = e;
    return wgpuDeviceCreateBindGroup(g_device, &d);
}

void rebuild_group() {
    if (g_group) wgpuBindGroupRelease(g_group);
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
        if (g_data) wgpuBufferRelease(g_data);
        g_data_size = std::max<std::uint64_t>(g_data_size * 2, (data_bytes + (4u << 20) - 1) & ~((4ull << 20) - 1));
        g_data = make_buffer(g_data_size, WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst |
            (g_texture_resident.buffer ? WGPUBufferUsage_CopySrc : WGPUBufferUsage(0)));
        changed = true;
    }
    const std::uint64_t param_bytes = std::max<std::uint64_t>(g_param_records.size(), 1) * kParamStride;
    if (param_bytes > g_params_size) {
        if (g_params) wgpuBufferRelease(g_params);
        g_params_size = std::max<std::uint64_t>(g_params_size * 2, std::max<std::uint64_t>(param_bytes, 64 * 1024));
        g_params = make_buffer(g_params_size, WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
        changed = true;
    }
    if (changed || !g_group) rebuild_group();
}

WGPUBindGroup make_blit_group(WGPUBuffer pixels, std::uint64_t offset = 0,
                             std::uint64_t bytes = WGPU_WHOLE_SIZE, WGPUTextureView texture = nullptr) {
    WGPUBindGroupEntry entries[]{WGPU_BIND_GROUP_ENTRY_INIT,WGPU_BIND_GROUP_ENTRY_INIT,WGPU_BIND_GROUP_ENTRY_INIT};
    entries[0].binding = 0; entries[0].buffer = pixels; entries[0].offset = offset; entries[0].size = bytes;
    entries[1].binding = 1; entries[1].buffer = g_blit_params; entries[1].size = 32;
    entries[2].binding = 2; entries[2].textureView = texture ? texture : g_blit_dummy_view;
    auto desc = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    desc.layout = g_blit_layout; desc.entryCount = std::size(entries); desc.entries = entries;
    return wgpuDeviceCreateBindGroup(g_device,&desc);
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
                command.reset(wgpuCommandEncoderFinish(encoder.get(),nullptr));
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
WGPUDevice owner{};
struct Blit {
    RetainedPicture picture{};
    std::unique_ptr<std::remove_pointer_t<WGPUBindGroup>,decltype(&wgpuBindGroupRelease)> group{nullptr,wgpuBindGroupRelease};
    WGPUBindGroup binding() const { return group.get(); }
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
    wgpuBindGroupAddRef(g_scene_texture.group);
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
            output->warm_banks(ordinals,completed(),[](WGPUTextureView view) {
                return make_blit_group(g_scratch,0,WGPU_WHOLE_SIZE,view);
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

WindowReceipts encode_picture(WGPUCommandEncoder enc,WGPUTextureView present_view,const RetainedPicture &picture,
                              const std::uint32_t (&words)[8],WGPUBindGroup retained_group = nullptr,bool canonical = true) {
    wt::Scope s(wt::kRenderPass);
    WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    color.view = present_view;
    color.loadOp = WGPULoadOp_Clear;
    color.storeOp = WGPUStoreOp_Store;
    color.clearValue = WGPUColor{0.0, 0.0, 0.0, 1.0};
    WGPURenderPassDescriptor rd = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
    rd.colorAttachmentCount = 1;
    rd.colorAttachments = &color;
    WGPURenderPassEncoder rp = wgpuCommandEncoderBeginRenderPass(enc, &rd);
    // present() sealed these dimensions with this picture's blit parameters.
    // Never re-read a mutable display preference when encoding its viewport.
    const auto rect=picture_viewport(words);
    wgpuRenderPassEncoderSetViewport(rp, static_cast<float>(rect.x), static_cast<float>(rect.y),
                                    static_cast<float>(rect.width), static_cast<float>(rect.height), 0.0f, 1.0f);
    wgpuRenderPassEncoderSetPipeline(rp, g_blit);
    wgpuRenderPassEncoderSetBindGroup(rp, 0, retained_group ? retained_group :
        picture.texture_scene ? g_scene_texture.group : picture.pc_scene ? g_scene_group : g_blit_group, 0, nullptr);
    wgpuRenderPassEncoderDraw(rp, 3, 1, 0, 0);
    const auto receipts=encode_window_ui(rp,picture.window,rect,canonical);
    if (canonical && g_overlay.on && g_overlay.group && g_surface_width && g_surface_height) {
        // the panel's own rectangle, cut to the window (a window made smaller than the panel shows its top left part)
        const std::uint32_t ox = std::min(g_overlay.x, g_surface_width - 1), oy = std::min(g_overlay.y, g_surface_height - 1);
        const std::uint32_t ow = std::min(g_overlay.width, g_surface_width - ox), oh = std::min(g_overlay.height, g_surface_height - oy);
        wgpuRenderPassEncoderSetScissorRect(rp, 0, 0, g_surface_width, g_surface_height); // independent of the HUD aperture
        wgpuRenderPassEncoderSetViewport(rp, static_cast<float>(ox), static_cast<float>(oy), static_cast<float>(ow), static_cast<float>(oh), 0.0f, 1.0f);
        wgpuRenderPassEncoderSetPipeline(rp, g_overlay.pipeline);
        wgpuRenderPassEncoderSetBindGroup(rp, 0, g_overlay.group, 0, nullptr);
        wgpuRenderPassEncoderDraw(rp, 3, 1, 0, 0);
    }
    wgpuRenderPassEncoderEnd(rp);
    wgpuRenderPassEncoderRelease(rp);
    if (canonical && &picture==&g_picture && g_present_capture.armed())
        g_present_capture.encode(g_device,enc,post::g_present_texture,picture.capture_frame,words,g_video_limits.maxBufferSize);
    return receipts;
}

// Even if the display changed during acquire, finish that drawable with the
// complete original left picture, without a second source/window receipt.
bool encode_motion_picture(WGPUCommandEncoder enc,WGPUTextureView view,
                           const RetainedPicture &left,const RetainedPicture &right,
                           WGPUBindGroup left_group,WGPUBindGroup interior_group,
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

void fill_post_picture(post::Job &j, WGPUTextureView view, std::uint64_t frame) {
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

// Present an already sealed source. Its field data (or the native scene copy)
// precedes this submit on the same queue; pending GS/native recording belongs
// to the next source. Do not stage it or make it share the swapchain command
// buffer, or retire its arena, CLUT or decode epoch here.
void submit_retained_picture(WGPUTextureView view,std::uint64_t frame,const RetainedPicture &picture,
                             WGPUBindGroup retained_group) {
    // The caller owns the last handoff and admitted this slot before
    // acquire. Never wait on a GPU submission while holding its surface image.
    require_live_device();
    // This job writes the swapchain/UI (and optionally the host capture),
    // not guest VRAM. Do not revoke readback leases merely for presenting.
    const bool async = can_post() && !hw::scene_pending();
    const bool post_blit = async && post::mode() == 1;
    if (!post_blit) write_blit();
    WGPUCommandEncoder enc;
    {
        wt::Scope s(wt::kEncoder);
        enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
    }
    g_encoded_window_receipts=encode_picture(enc,view,picture,post::g_blit,retained_group);
    if (wt::g_on) ++wt::g_submits;
    ++g_submits;
    post::g_presented_async = async;
    if (async) {
        auto &j = post::slot();
        j.enc = enc;
        j.readback_profile = {};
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
    WGPUCommandBuffer cmd;
    {
        const LiveStep step{LiveStep::finish, "retained", picture.frame, 0, g_live_submissions.size};
        wt::Scope s(wt::kFinish);
        cmd = wgpuCommandEncoderFinish(enc, nullptr);
    }
    {
        wt::Scope s(wt::kSubmit);
        g_live_submissions.submit(cmd, "retained", picture.frame);
        wgpuCommandBufferRelease(cmd);
        wgpuCommandEncoderRelease(enc);
    }
    hw::memlog_tick(g_instance, g_queue, frame_count());
    // The inline caller polls after completing the acquired surface image.
}

// A direct-color draw does not read a palette. If the next load writes the
// same entries, it entirely supersedes that singleton's contribution, even
// if VRAM (or the requested source) changed in between. Inherit the older
// base, and leave the surviving read exactly where it was. The last slot is
// always produced; CPU palette/identity observers follow every guest load.
std::uint64_t g_clut_dispatches_covered = 0;
unsigned cover_direct_clut_loads() {
    if (g_clut_loads < 2 || !g_pre.empty() || !g_batch.prims.empty() ||
        hse::raster_count ||
        at1_scene_provenance::enabled.load(std::memory_order_relaxed)) return 0;
    Command *previous = nullptr;
    unsigned covered = 0;
    for (auto &c : g_commands) {
        if (c.pipeline != kLoadClut) continue;
        const auto &p = g_param_records[c.param];
        auto *next = g_arena.data() + p[0];
        if (previous) {
            const auto *old = g_arena.data() + g_param_records[previous->param][0];
            if (old[1] == next[0] && old[10] == next[10] && g_clut_use[old[1]] == clut_direct) {
                previous->covered_clut = true;
                next[0] = old[0]; // WGSL's base for untouched entries in every chunk
                ++covered;
            }
        }
        previous = p[1] == 1 ? &c : nullptr;
    }
    g_clut_dispatches_covered += covered;
    return covered;
}

std::uint64_t g_clut_export_deferred{}, g_clut_source_native{}, g_upload_export_deferred{}, g_copy_export_deferred{}, g_copy_source_native{}, g_copy_resident{};

static hw::texture_import::Pages transfer_rectangle_pages(const std::uint32_t *p) {
    hw::texture_import::Pages pages;
    unsigned pw,ph;
    page_size(p[2],pw,ph);
    hw::texture_import::write_rectangle(pages,p[0],p[1],pw,ph,p[3],p[4],p[5],p[6]);
    return pages;
}

static bool copy_format_known(unsigned psm) {
    // Match source_memory.wgsl::locate. Do not infer a footprint for other
    // formats from page_size's default or from the other side of the copy.
    switch(psm) {
    case PSMCT32: case PSMCT24: case PSMCT16: case PSMCT16S:
    case PSMT8: case PSMT4: case PSMT8H: case PSMT4HL: case PSMT4HH:
    case PSMZ32: case PSMZ24: case PSMZ16: case PSMZ16S:
        return true;
    default:
        return false;
    }
}

hw::texture_import::Pages transfer_write_pages(const Command &c) {
    const auto &p=g_param_records[c.param];
    if (c.pipeline!=kUpload) return transfer_rectangle_pages(p.data());
    hw::texture_import::Pages writes;
    const auto *record=g_arena.data()+p[0];
    for (unsigned i=0;i<p[1];++i,record+=12) {
        unsigned pw,ph;
        page_size(record[2],pw,ph);
        hw::texture_import::write_upload(writes,record,pw,ph);
    }
    return writes;
}

// Match clut_read's CSM1 permutation (rectangular extent) and CSM2 row,
// covering every physical page of every record, including unaligned CBP
// and VRAM wrap. Unclassified CPSM uses the original export boundary.
hw::texture_import::Pages palette_read_pages(const Command &c) {
    hw::texture_import::Pages reads;
    const auto &p=g_param_records[c.param];
    const auto *r=g_arena.data()+p[0];
    for (unsigned i=0;i<p[1];++i,r+=12) {
        switch (r[3]) {
        case PSMCT32: case PSMCT24: case PSMCT16: case PSMCT16S: break;
        default: return reads.set();
        }
        unsigned pw,ph;
        page_size(r[3],pw,ph);
        if (r[4]) hw::texture_import::write_rectangle(reads,r[2],r[7],pw,ph,r[8]*16,r[9],r[6]?256:16,1);
        else hw::texture_import::write_rectangle(reads,r[2],1,pw,ph,0,0,r[6]?16:8,r[6]?16:2);
    }
    return reads;
}

struct PackedClutBatch {
    static constexpr unsigned max_loads=16;
    unsigned first{}, end{}, param{};
    hw::texture_import::Pages reads;
};

static PackedClutBatch plan_packed_clut_batch(unsigned first,unsigned end) {
    const unsigned count=end-first;
    if (count<2 || count>PackedClutBatch::max_loads) return {};
    PackedClutBatch batch{first,end,static_cast<unsigned>(g_param_records.size()),{}};
    std::array<std::uint32_t,kParamStride/4> params{};
    constexpr unsigned roots=3+PackedClutBatch::max_loads;
    static_assert(roots+PackedClutBatch::max_loads<=params.size());
    params[1]=count;
    unsigned first_out=0,band=0;
    for (unsigned i=0;i<count;++i) {
        const auto &c=g_commands[first+i];
        const auto &p=g_param_records[c.param];
        if (c.covered_clut || p[1]!=1 || p[0]>g_arena.size() || g_arena.size()-p[0]<12) return {};
        const auto *r=g_arena.data()+p[0];
        if (r[2]>0x3fffu || r[3]!=PSMCT32 || r[4] || (r[10]&65535u)>=512 ||
            (r[10]>>16)!=(r[6] ? 256u : 16u)) return {};
        if (!i) {
            first_out=r[1];band=r[10];
            if (!first_out || first_out>kClutSlots-count) return {};
            params[2]=band==(256u<<16) ? 1u : 2u;
        }
        if (r[1]!=first_out+i || r[10]!=band || r[0]>=kClutSlots) return {};
        // Every load in this group replaces the same entries. Trace the
        // untouched entries to the first ancestor outside the output slots.
        unsigned root=r[0];
        if (root>=first_out && root<first_out+count) {
            if (root>=first_out+i) return {};
            root=params[roots+root-first_out];
        }
        params[roots+i]=root;params[3+i]=p[0];
        batch.reads|=palette_read_pages(c);
    }
    g_param_records.push_back(params);
    return batch;
}

static std::vector<PackedClutBatch> plan_packed_clut_batches() {
    static const bool enabled=os::env("AT1_PACKED_CLUT_FRONT_QA")!="0";
    static const bool eager=os::env("AT1_PACKED_EXPORT_EAGER_QA")=="1";
    std::vector<PackedClutBatch> batches;
    if (!enabled || eager || g_clut_loads<2 || !hw::scene_pending() || g_ordered_rgb24.size ||
        g_fmv_seal.group || hse::raster_count || at1_scene_provenance::enabled.load(std::memory_order_relaxed))
        return batches;
    const unsigned size=static_cast<unsigned>(g_commands.size());
    for (unsigned first=0;first<size;) {
        if (g_commands[first].pipeline!=kLoadClut) {++first;continue;}
        unsigned end=first+1;
        while (end<size && end-first<PackedClutBatch::max_loads && g_commands[end].pipeline==kLoadClut) ++end;
        if (auto batch=plan_packed_clut_batch(first,end);batch.end) batches.push_back(batch);
        first=end;
    }
    return batches;
}

// Opt-in CPU wall-clock census for at most three adjacent GS source markers.
// Keep AT1_RENDER_TAIL_TRACE off for an uncontaminated scene span: its
// per-call stderr writes are outside the existing scene-render-passes timer.
struct EncodeFrontierTrace {
    using Clock = tail_trace::Clock;
    enum Phase { scene, prefix, prefix_finish, prefix_queue, prefix_fence, rgb24,
                 proof, export_planes, dispatch, publish, suffix, phase_count };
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
    bool async{},bounded_stream{};
    unsigned coalesced_cuts{},posted_prefixes{};
    Clock::duration posted_finish{},posted_join{},suffix_prefinish{};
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
            "scene_ns=%lld scene_calls=%u prefix_ns=%lld prefixes=%u prefix_finish_ns=%lld prefix_queue_ns=%lld prefix_fence_ns=%lld coalesced_cuts=%u bounded_stream=%u posted_prefixes=%u posted_finish_ns=%lld posted_join_ns=%lld suffix_prefinish_ns=%lld "
            "rgb24_ns=%lld rgb24_calls=%u proof_ns=%lld export_ns=%lld dispatch_ns=%lld publish_ns=%lld suffix_ns=%lld other_ns=%lld "
            "records=%u,%u,%u,%u,%u,%u,%u,%u xfers=%u,%u,%u,%u,%u,%u,%u,%u exports=%u,%u,%u,%u,%u,%u,%u,%u\n",
            static_cast<unsigned long long>(frame),static_cast<unsigned long long>(serial),
            ns(begin.time_since_epoch()),ns(end.time_since_epoch()),unsigned(async),
            t(scene),n(scene),t(prefix),n(prefix),t(prefix_finish),t(prefix_queue),t(prefix_fence),coalesced_cuts,
            unsigned(bounded_stream),posted_prefixes,ns(posted_finish),ns(posted_join),ns(suffix_prefinish),
            t(rgb24),n(rgb24),t(proof),t(export_planes),t(dispatch),t(publish),t(suffix),
            wall-t(scene)-t(rgb24)-t(proof)-t(export_planes)-t(dispatch)-t(publish)-t(suffix),
            records[0],records[1],records[2],records[3],records[4],records[5],records[6],records[7],
            transfers[0],transfers[1],transfers[2],transfers[3],transfers[4],transfers[5],transfers[6],transfers[7],
            exports[0],exports[1],exports[2],exports[3],exports[4],exports[5],exports[6],exports[7]);
    }
};

// A same-executable A/B for the dense native-draw/CLUT stream. Keep the
// established physical bound by default until the target backend has proved
// that fewer, larger command buffers are faster and remain within its budget.
static bool bounded_scene_encoder_stream() {
    if (g_commands.size()>96 || g_ordered_rgb24.size || g_fmv_seal.group || hse::raster_count) return false;
    std::uint64_t primitives=0;
    bool palette=false;
    for (const auto &c:g_commands) {
        if (c.pipeline==kLoadClut) { palette=true; continue; }
        if (c.pipeline!=kSceneDraw || c.mip) return false;
        primitives+=c.primitives;
    }
    return palette && primitives && primitives<=1024;
}

void submit(WGPUTextureView present_view, std::uint64_t present_frame, ReadbackCopy readback) {
    const GifWork::Scope sample(GifWork::submit);
    const auto profile = readback.source ? rb::render_token() : rb::Token{};
    require_live_device();
    if (g_commands.empty() && !present_view && !readback.source && !g_fmv_seal.group
        && !hw::scene_pending() && !g_ordered_rgb24.size
        ) {
        post::g_blit_pending = false;
        return;
    }
    auto *const gif_work = GifWork::active;
    const auto trace_frame = tail_trace::range().first ? tail_trace::source_frame : LiveStep::threshold_ms() ? frame_count() : 0;
    const tail_trace::Scope source_submit("host-submit",trace_frame,g_commands.size(),present_view != nullptr);
    if (gif_work) {
        ++gif_work->submits;
        gif_work->clut_loads += g_clut_loads;
    }
    // The prior worker owns its command buffer and its own arena/records
    // (swapped into Job in mode 1). Prepare this source's CPU stream before
    // waiting; shared GPU buffers and indexed admission still follow drain.
    unsigned covered_cluts{};
    std::vector<PackedClutBatch> palette_batches;
    {
        const tail_trace::Scope prepare("source-cpu-prepare",trace_frame,g_commands.size(),g_clut_loads);
        place_shapes();
        if(at1_scene_provenance::enabled.load(std::memory_order_relaxed))
            at1_scene_provenance::gpu_capture(g_serial,g_commands,g_param_records,
                std::span<const std::uint32_t>(g_arena.data(),g_arena.size()),
                std::span<const std::uint32_t>(g_shapes.words.data(),g_shapes.begin),
                [](const Command &c){return c.pipeline==kSceneDraw;});
        covered_cluts=cover_direct_clut_loads();
        palette_batches=plan_packed_clut_batches();
    }
    {
        const GifWork::Scope sample(GifWork::drain);
        rb::Scope draining(profile, rb::submit_drain_ns);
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
            if (index >= g_commands.size() || std::ranges::any_of(
                    std::span(g_ordered_rgb24.items).first(g_ordered_rgb24.size),
                    [index](const auto &item) { return item.before==index; })) return hw::SceneCommand::barrier;
            const auto &cmd = g_commands[index];
            if (cmd.pipeline == kLoadClut) return hw::SceneCommand::palette;
            if (cmd.pipeline != kSceneDraw || cmd.mip) return hw::SceneCommand::barrier;
            const auto &p = g_param_records[cmd.param];
            return p[5]==p[6] ? hw::SceneCommand::raster : hw::SceneCommand::frozen_raster;
        }, g_param_records);
    }
    if (ps2::hitch::on()) {
        for (const Command &c : g_commands) {
            if (c.covered_clut) continue;
            ++g_hitch_now.commands[c.pipeline];
            g_hitch_now.groups[c.pipeline] += static_cast<std::uint64_t>(c.x) * c.y;
            if (gif_work) gif_work->clut_dispatches += c.pipeline == kLoadClut;
        }
        g_hitch_now.arena_bytes += g_arena.size() * 4;
        ++g_hitch_now.submits;
        if (gif_work) {
            gif_work->arena_bytes += g_arena.size()*4;
            gif_work->commands += g_commands.size() - covered_cluts;
        }
    }
    if (tail_trace::includes(trace_frame) && g_commands.size() >= 128) {
        std::array<unsigned,kPipelines> records{}, dispatched{};
        for (const auto &c : g_commands) {
            ++records[c.pipeline];
            if (!c.covered_clut) ++dispatched[c.pipeline];
        }
        std::fprintf(stderr,"[at1-tail-work] source=%llu serial=%llu raw=%zu raster=%u/%u clut=%u/%u upload=%u/%u pc_scene=%u\n",
            static_cast<unsigned long long>(trace_frame),static_cast<unsigned long long>(g_serial),g_commands.size(),
            dispatched[kSceneDraw],records[kSceneDraw],dispatched[kLoadClut],records[kLoadClut],
            dispatched[kUpload],records[kUpload],unsigned(card_work));
    }
    // the submit thread takes the writes, finish, submit and present (post above); a present only with its surface texture (present())
    const bool async = can_post() && (!present_view || post::g_present_texture);
    rb::add(profile, rb::submit_posted, async ? 1 : 0);
    post::g_presented_async = false;
    const bool post_writes = async && post::mode() == 1;
    const bool post_blit = post::g_blit_pending && post_writes && present_view;
    std::optional<EncodeFrontierTrace> frontier;
    const auto source = tail_trace::source_frame;
    if (EncodeFrontierTrace::admit(source)) frontier.emplace(source,g_serial);
    auto *const trace = frontier ? &*frontier : nullptr;
    static const bool coalesce_cuts=os::env("AT1_SCENE_ENCODER_COALESCE_QA")=="1";
    // Reuse the existing submit worker whenever this source can overlap
    // recording safely. The switch now only supplies the inline A/B control.
    static const bool inline_prefixes=os::env("AT1_SCENE_PREFIX_POST_QA")=="0";
    const bool parallel_source=async && card_work && !readback.source && !g_present_capture.armed();
    const bool bounded=(trace || coalesce_cuts) && parallel_source && bounded_scene_encoder_stream();
    if (trace) trace->bounded_stream=bounded;
    // Prefixes still execute in source order, including mixed packed uploads.
    // Unlike coalescing, moving Finish does not enlarge the physical chunks.
    const bool overlap_prefixes=parallel_source && !inline_prefixes && !coalesce_cuts;
    struct ChunkState {
        bool deferred_upload;
        std::uint64_t frame;
        EncodeFrontierTrace *trace;
        bool pair_epochs, post_prefixes, kept_cut{}, pending{};
        unsigned submitted{};

        ~ChunkState() {
            if (!pending) return;
            post::drain();
            if (const auto command=std::exchange(post::slot().finished_prefix,nullptr))
                wgpuCommandBufferRelease(command);
        }
        void publish(WGPUCommandBuffer command,WGPUCommandEncoder encoder=nullptr) {
            {
                const SceneMotionOutput::Encoder previous(encoder);
                const SceneMotionOutput::Commands completed(command);
                require_live_device();
                if (!completed) throw std::runtime_error("Cannot finish mandatory native scene prefix");
                if (post_prefixes) admit_next();
                const EncodeFrontierTrace::Scope queue_span(trace,EncodeFrontierTrace::prefix_queue);
                g_live_submissions.submit(completed.get(),"native-scene-chunk",frame,g_commands.size());
            }
            ++submitted;
            ++g_submits;
            if (wt::g_on) ++wt::g_submits;
            if (!post_prefixes) admit_next();
        }
        void admit_next() {
            const EncodeFrontierTrace::Scope fence_span(trace,EncodeFrontierTrace::prefix_fence);
            g_live_submissions.admit("native-scene-chunk",frame);
        }
        void retire_prefix() {
            if (!std::exchange(pending,false)) return;
            const auto begin=trace ? EncodeFrontierTrace::Clock::now() : EncodeFrontierTrace::Clock::time_point{};
            post::drain();
            auto &j=post::slot();
            if (trace) {
                trace->posted_join+=EncodeFrontierTrace::Clock::now()-begin;
                trace->posted_finish+=j.prefix_finish_wall;
            }
            publish(std::exchange(j.finished_prefix,nullptr));
        }
        void split(WGPUCommandEncoder &encoder) {
            // The renderer ended its open pass at every logical cut.
            // Coalescing retains at most one extra logical epoch.
            if (pair_epochs) {
                kept_cut=!kept_cut;
                if (kept_cut) {
                    if (trace) ++trace->coalesced_cuts;
                    return;
                }
            }
            const EncodeFrontierTrace::Scope prefix_span(trace,EncodeFrontierTrace::prefix);
            retire_prefix(); // submit the exact preceding prefix before this handoff
            const tail_trace::Scope prefix("native-scene-prefix",frame,submitted+1,g_live_submissions.size);
            if (std::exchange(deferred_upload,false)) {
                // Early encoders consume the complete logical arena. Queue
                // its one write on the render owner before the first cut.
                upload_data();
                wt::write(g_queue,g_params,0,g_param_records.data(),g_param_records.size()*kParamStride);
            }
            if (post_prefixes) {
                // CLUT and packed transfers are themselves encoded commands.
                // An immediate write to shared queue state drains this prefix
                // first through PrefixBoundary, as does the next cut.
                auto &j=post::slot();
                j.enc=encoder;
                j.trace_route="native-scene-prefix-post";
                j.trace_frame=frame;
                j.trace_commands=g_commands.size();
                j.finish_prefix_only=true;
                pending=true;
                if (trace) ++trace->posted_prefixes;
                post::go();
            } else {
                WGPUCommandBuffer command;
                {
                    const EncodeFrontierTrace::Scope finish_span(trace,EncodeFrontierTrace::prefix_finish);
                    const LiveStep step{LiveStep::finish,"native-scene-chunk",frame,g_commands.size(),g_live_submissions.size};
                    command=wgpuCommandEncoderFinish(encoder,nullptr);
                }
                publish(command,encoder);
            }
            encoder=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
        }
    };
    ChunkState chunk_state{post_writes,trace_frame,trace,bounded && coalesce_cuts,overlap_prefixes};
    std::optional<ordered_scene_queue::PrefixBoundary> prefix_boundary;
    if (overlap_prefixes) prefix_boundary.emplace(g_queue,&chunk_state,[](void *context) {
        static_cast<ChunkState *>(context)->retire_prefix();
    });
    hw::SceneEncodeChunks chunks{&chunk_state,[](void *opaque,WGPUCommandEncoder &encoder) {
        static_cast<ChunkState *>(opaque)->split(encoder);
    }};
    if (!post_blit) write_blit();  // first, as present() did before
    if (!post_writes) {
        const GifWork::Scope detail(GifWork::buffer);
        upload_data();
        wt::write(g_queue, g_params, 0, g_param_records.data(), g_param_records.size() * kParamStride);
    }
    if (g_query_ready) {
        wt::Scope s(wt::kCopy);
        const void *mapped = wgpuBufferGetConstMappedRange(g_query_read, 0, 16);
        if (mapped) {
            std::uint64_t t[2];
            std::memcpy(t, mapped, sizeof t);
            if (t[1] > t[0]) {
                g_measured_ns += t[1] - t[0];
                ++g_measured;
            }
        }
        wgpuBufferUnmap(g_query_read);
        g_query_ready = g_query_pending = false;
    }
    const bool measure = g_timestamps && !g_query_pending && !card_work;
    if (wt::g_on) ++wt::g_submits;
    WGPUCommandEncoder enc;
    std::optional<GifWork::Scope> encoding;
    if (gif_work) encoding.emplace(GifWork::encode);
    {
        wt::Scope s(wt::kEncoder);
        enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
    }
    const auto resident_skipped=encode_resident_textures(enc);
    const auto tail_encode_from = tail_trace::includes(trace_frame) ? tail_trace::Clock::now() : tail_trace::Clock::time_point{};
    if (trace) { trace->async=async; trace->begin=EncodeFrontierTrace::Clock::now(); }
    WGPUPassTimestampWrites writes = WGPU_PASS_TIMESTAMP_WRITES_INIT;
    writes.querySet = g_queries;
    writes.beginningOfPassWriteIndex = 0;
    writes.endOfPassWriteIndex = 1;
    WGPUComputePassDescriptor cd = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
    if (measure) cd.timestampWrites = &writes;
    WGPUComputePassEncoder pass = nullptr;
    const auto open_transfer_pass = [&] {
        wt::Scope s(wt::kBeginPass);
        pass = wgpuCommandEncoderBeginComputePass(enc, &cd);
    };
    // A mixed source can start with a native render pass or contain covered
    // memory commands. Open a conversion pass only for actual source transfers.
    if (!card_work) open_transfer_pass();
    Pipeline current = kPipelines;
    bool current_mip = false;
    ++g_submits;
    ++g_total_passes;
    const auto hse_submission=prepare_hse(false)?g_serial:0;
    std::uint32_t command_index = 0;
    std::size_t next_rgb24 = 0;
    const auto record_rgb24 = [&] {
        if (next_rgb24 == g_ordered_rgb24.size || g_ordered_rgb24.items[next_rgb24].before != command_index) return;
        const EncodeFrontierTrace::Scope frontier_span(trace,EncodeFrontierTrace::rgb24);
        if (!pass) open_transfer_pass();
        g_ordered_rgb24.encode(pass,command_index,next_rgb24);
        current=kPipelines; // the next original dispatch must restore its bindings
    };
    const auto record_scene = [&](std::uint32_t upto,std::span<const hw::ScenePaletteLatch> latches = {}) {
        const EncodeFrontierTrace::Scope frontier_span(trace,EncodeFrontierTrace::scene);
        pass = hw::scene_encode(enc,upto,pass,g_group,&chunks,latches);
    };
    static const bool join_palette_scene=os::env("AT1_PACKED_CLUT_SCENE_QA")!="0";
    std::uint32_t resident_write_index=0;
    std::size_t next_palette_batch=0;
    unsigned palette_recorded_end=0,scene_encoded_end=0;
    const auto publish_palette=[](const Command &c) {
        const auto &p=g_param_records[c.param];
        for (unsigned i=0;i<p[1];++i)
            hw::source_palette_written(g_arena.data()+p[0]+i*12);
    };
    for (const Command &c : g_commands) {
        if (trace) ++trace->records[c.pipeline];
        if (command_index<scene_encoded_end) { ++command_index; continue; }
        if (card_work && hw::scene_before(command_index)) {
            // A native marker has no packed GPU dispatch. Let the scene
            // renderer keep its pass across adjacent markers, up to the first
            // real transfer or separately ordered RGB24 operation.
            auto frontier=command_index;
            const auto rgb_frontier=next_rgb24<g_ordered_rgb24.size ?
                g_ordered_rgb24.items[next_rgb24].before : g_commands.size();
            while (frontier<rgb_frontier && frontier<g_commands.size() &&
                   frontier-command_index<32 && native_command(g_commands[frontier].pipeline))
                ++frontier;
            record_scene(frontier);
            current = kPipelines;
        }
        record_rgb24();
        ++command_index;
        if(command_index==resident_write_index) {
            hw::source_memory_written(transfer_write_pages(c));
            continue;
        }
        if (native_command(c.pipeline)) continue;
        if (c.covered_clut) continue; // still service native operations at this index
        if (next_palette_batch<palette_batches.size() && palette_batches[next_palette_batch].first+1==command_index) {
            const auto &packed_cluts=palette_batches[next_palette_batch++];
            if (!hw::dirty_surfaces_touch(packed_cluts.reads) &&
                hw::scene_palette_batch_disjoint(packed_cluts.end-1,packed_cluts.reads)) {
                const EncodeFrontierTrace::Scope frontier_span(trace,EncodeFrontierTrace::dispatch);
                if (!pass) open_transfer_pass();
                if (current!=kLoadClut) wgpuComputePassEncoderSetPipeline(pass,g_pipelines[kLoadClut]);
                current=kLoadClut;
                current_mip=false;
                const std::uint32_t offset=packed_cluts.param*kParamStride;
                const auto loads=packed_cluts.end-packed_cluts.first;
                wgpuComputePassEncoderSetBindGroup(pass,0,g_group,1,&offset);
                wgpuComputePassEncoderDispatchWorkgroups(pass,loads,1,1);
                ++g_dispatches[kLoadClut];
                if (trace) ++trace->transfers[kLoadClut];
                palette_recorded_end=packed_cluts.end;
                if (tail_trace::includes(trace_frame))
                    std::fprintf(stderr,"[packed-clut-batch] frame=%llu first=%u end=%u loads=%u\n",
                                 static_cast<unsigned long long>(trace_frame),packed_cluts.first,packed_cluts.end,loads);
            }
        }
        if (command_index<=palette_recorded_end) {
            {
                const EncodeFrontierTrace::Scope frontier_span(trace,EncodeFrontierTrace::publish);
                publish_palette(c);
            }
            if (join_palette_scene) {
                std::array<hw::ScenePaletteLatch,PackedClutBatch::max_loads-1> latches{};
                const unsigned count=palette_recorded_end-command_index;
                for (unsigned i=0;i<count;++i) {
                    const unsigned frontier=command_index+i;
                    const auto &p=g_param_records[g_commands[frontier].param];
                    latches[i]={frontier,g_arena.data()+p[0]};
                }
                // Replay original palette revisions at each intervening scene frontier.
                record_scene(palette_recorded_end-1,std::span(latches).first(count));
                current=kPipelines;
                scene_encoded_end=palette_recorded_end;
            }
            continue;
        }
        if (trace) ++trace->transfers[c.pipeline];
        hw::texture_import::Pages writes;
        // Ordered dispatches in a compute pass preserve storage dependencies.
        // For a classified packed footprint, only its dirty alias components
        // become packed. CPU readbacks and unclassified commands still export
        // the whole native frontier.
        std::optional<hw::texture_import::Pages> required;
        bool needs_export = [&] {
            const EncodeFrontierTrace::Scope frontier_span(trace,EncodeFrontierTrace::proof);
            if (c.pipeline==kUpload || c.pipeline==kCopyWrite) writes=transfer_write_pages(c);
            if (!hw::has_dirty_surfaces()) return false;
            static const bool eager_reference=os::env("AT1_PACKED_EXPORT_EAGER_QA")=="1";
            if (eager_reference) return true;
            if (c.pipeline==kLoadClut) required=palette_read_pages(c);
            else if (c.pipeline==kUpload) required=writes;
            else if ((c.pipeline==kCopyRead || c.pipeline==kCopyWrite) &&
                     copy_format_known(g_param_records[c.param][2])) {
                // The two copy dispatches communicate through their
                // ordered scratch buffer. The write includes masked reads
                // of the very same packed pages.
                required=c.pipeline==kCopyWrite ? writes : transfer_rectangle_pages(g_param_records[c.param].data());
            }
            if (!required || hw::dirty_surfaces_touch(*required)) return true;
            if(c.pipeline==kLoadClut) ++g_clut_export_deferred;
            else if(c.pipeline==kUpload) ++g_upload_export_deferred;
            else ++g_copy_export_deferred;
            return false;
        }();
        WGPUBindGroup palette_group=nullptr;
        if(needs_export && required && c.pipeline==kLoadClut && g_native_clut_pipeline) {
            const auto &p=g_param_records[c.param];
            const auto *r=g_arena.data()+p[0];
            bool known=p[1]>0 && p[1]<=kClutSubmitLoads;
            for(unsigned i=0;known && i<p[1];++i) {
                const auto cpsm=r[i*12+3];
                known=cpsm==PSMCT32 || cpsm==PSMCT24 || cpsm==PSMCT16 || cpsm==PSMCT16S;
            }
            if(known) if(const auto raw=hw::gather_native_palette(enc,pass,g_data,p[0],p[1],g_scale,*required)) {
                palette_group=make_group(g_params,g_data,raw);
                if(!palette_group) throw std::runtime_error("Cannot bind gathered native palette");
                needs_export=false;
                ++g_clut_source_native;
                current=kPipelines; // gather used its own compute pipeline
            }
        }
        if(needs_export && required && c.pipeline==kCopyRead && command_index<g_commands.size() &&
           g_commands[command_index].pipeline==kCopyWrite) {
            const auto &pair=g_commands[command_index];
            const auto &read=g_param_records[c.param];
            const auto &write=g_param_records[pair.param];
            if(read[5]==write[5] && read[6]==write[6] &&
               hw::copy_resident_attachment(enc,pass,command_index+1,!chunks.split || chunks.work<512,
                                            g_scratch,std::uint64_t(g_copy_words)*4,
                                       read.data(),write.data(),g_scale,*required,transfer_write_pages(pair))) {
                resident_write_index=command_index+1;
                ++g_copy_resident;
                current=kPipelines;
                continue;
            }
        }
        if (needs_export && required && c.pipeline==kCopyRead &&
            hw::copy_native_attachment(enc,pass,g_scratch,g_param_records[c.param].data(),g_scale,*required)) {
            ++g_copy_source_native;
            current=kPipelines; // restore packed bindings for the following write
            continue;
        }
        if (needs_export) {
            const EncodeFrontierTrace::Scope frontier_span(trace,EncodeFrontierTrace::export_planes);
            if (trace) ++trace->exports[c.pipeline];
            if (pass) {
                wgpuComputePassEncoderEnd(pass);
                wgpuComputePassEncoderRelease(pass);
                pass=nullptr;
            }
            hw::export_dirty_surfaces(enc,required ? &*required : nullptr);
            current=kPipelines;
        }
        ++g_dispatches[c.pipeline];
        const std::uint32_t offset = c.param * kParamStride;
        {
            const EncodeFrontierTrace::Scope frontier_span(trace,EncodeFrontierTrace::dispatch);
            if (!pass) open_transfer_pass();
            if (palette_group || c.pipeline != current || c.mip != current_mip) {
                wt::Scope s(wt::kSetPipeline);
                wgpuComputePassEncoderSetPipeline(pass, palette_group ? g_native_clut_pipeline : g_pipelines[c.pipeline]);
                current = c.pipeline;
                current_mip = c.mip;
            }
            {
                wt::Scope s(wt::kSetGroup);
                wgpuComputePassEncoderSetBindGroup(pass, 0, palette_group ? palette_group : g_group, 1, &offset);
            }
            wt::Scope s(wt::kDispatch);
            wgpuComputePassEncoderDispatchWorkgroups(pass, c.x, c.y, 1);
        }
        if(palette_group) {
            wgpuBindGroupRelease(palette_group);
            current=kPipelines; // the next command restores the ordinary specialization
        }
        {
            const EncodeFrontierTrace::Scope frontier_span(trace,EncodeFrontierTrace::publish);
            if (c.pipeline==kUpload || c.pipeline==kCopyWrite) {
                hw::source_memory_written(writes);
            } else if (c.pipeline==kLoadClut) {
                publish_palette(c);
            }
        }
    }
    if (card_work) record_scene(~0u);
    const auto suffix_begin = trace ? EncodeFrontierTrace::Clock::now() : EncodeFrontierTrace::Clock::time_point{};
    const auto rgb24_before_suffix = trace ? trace->phases[EncodeFrontierTrace::rgb24].wall : EncodeFrontierTrace::Clock::duration{};
    std::uint64_t motion_seal{};
    if (const auto requested=std::exchange(motion::request,0)) {
        if (card_work) motion::recipe=hw::take_scene_motion(requested,motion::layout);
        if (motion::recipe) motion_seal=requested;
        else { ++motion::refused; ++motion::seal_refused; g_picture.motion_deadline={}; }
    }
    record_rgb24();
    if (next_rgb24 != g_ordered_rgb24.size) {
        std::fputs("[gpu] committed native RGB24 work missed its command frontier\n",stderr);
        std::abort();
    }
    g_ordered_rgb24.size=0;
    if (pass) {
        wt::Scope s(wt::kEndPass);
        wgpuComputePassEncoderEnd(pass);
        wgpuComputePassEncoderRelease(pass);
    }
    if (g_fmv_seal.group) fmv_scene_encode(enc);
    if (readback.source) hw::export_dirty_surfaces(enc);
    readback.encode(enc);
    if (measure) {
        wgpuCommandEncoderResolveQuerySet(enc, g_queries, 0, 2, g_query_resolve, 0);
        wgpuCommandEncoderCopyBufferToBuffer(enc, g_query_resolve, 0, g_query_read, 0, 16);
    }
    g_encoded_window_receipts=present_view ? encode_picture(enc,present_view,g_picture,post::g_blit) : WindowReceipts{};
    // All suffix recording (including the present pass) may overlap
    // Finish. Shared immediate writes already retire via PrefixBoundary.
    static const bool prefinish_qa=os::env("AT1_SCENE_SUFFIX_PREFINISH_QA")=="1";
    const bool prefinish=prefinish_qa && chunk_state.pending && !post::try_idle();
    SceneMotionOutput::Commands finished_suffix;
    if (prefinish) {
        const auto start=trace ? EncodeFrontierTrace::Clock::now() : EncodeFrontierTrace::Clock::time_point{};
        {
            const LiveStep step{LiveStep::finish,"native-scene-suffix-prefinish",trace_frame,
                                g_commands.size(),g_live_submissions.size};
            finished_suffix.reset(wgpuCommandEncoderFinish(enc,nullptr));
        }
        if (trace) trace->suffix_prefinish=EncodeFrontierTrace::Clock::now()-start;
        wgpuCommandEncoderRelease(std::exchange(enc,nullptr));
        require_live_device();
        if (!finished_suffix) throw std::runtime_error("Cannot finish mandatory native scene suffix");
    }
    if (trace)
        trace->phases[EncodeFrontierTrace::suffix].wall=EncodeFrontierTrace::Clock::now()-suffix_begin
            -(trace->phases[EncodeFrontierTrace::rgb24].wall-rgb24_before_suffix);
    // Finish does not publish any GPU work. Retire the prefix before handing
    // off the last buffer, which alone owns the source seal and present.
    if (chunk_state.pending) {
        SceneMotionOutput::Encoder suffix_owner(std::exchange(enc,nullptr));
        chunk_state.retire_prefix();
        enc=suffix_owner.release();
    }
    if (trace) trace->end=EncodeFrontierTrace::Clock::now();
    if (chunk_state.submitted && scene_audit_includes(frame_count()))
        std::fprintf(stderr,"[at1-native-submit] frame=%llu physical_submits=%u\n",
            static_cast<unsigned long long>(frame_count()),chunk_state.submitted+1);
    if (tail_encode_from != tail_trace::Clock::time_point{}) {
        const auto end=tail_trace::Clock::now();
        tail_trace::event("host-encode",trace_frame,g_commands.size(),card_work,tail_encode_from,end);
        if (card_work)
            tail_trace::event("native-scene-encoder-count",trace_frame,chunk_state.submitted+1,async,end,end);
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
        j.readback_profile = rb::post_token(profile);
        j.measure = measure;
        j.data = g_data;
        j.params = g_params;
        fill_post_picture(j, present_view, present_frame);
        j.admit_final_credit = overlap_prefixes && chunk_state.submitted;
        j.writes = chunk_state.deferred_upload;
        j.blit = post_blit;
        if (post_blit) std::memcpy(j.blit_words, post::g_blit, sizeof post::g_blit), post::g_blit_pending = false;
        if (chunk_state.deferred_upload) {
        if (wt::g_on) wt::g_bytes += g_arena.size() * 4 - resident_skipped +
            g_param_records.size() * kParamStride;
        // the frame's words go with the job and the drawing thread goes on with the job's emptied ones from last time
        std::swap(j.arena, g_arena);
        j.resident_transfers.swap(g_texture_resident.transfers);
        std::swap(j.records, g_param_records);
        }
        if (measure) g_query_pending = true;
        j.finished_suffix=finished_suffix.release();
        post::go();
        post::g_presented_async = present_view != nullptr;
    } else {
    const auto finish_from = rb::clock_ns(profile);
    WGPUCommandBuffer cmd;
    {
        const LiveStep step{LiveStep::finish, "source", trace_frame, g_commands.size(), g_live_submissions.size};
        const GifWork::Scope detail(GifWork::finish);
        wt::Scope s(wt::kFinish);
        cmd = wgpuCommandEncoderFinish(enc, nullptr);
    }
    {
        const GifWork::Scope detail(GifWork::queue);
        wt::Scope s(wt::kSubmit);
        require_live_device();
        g_live_submissions.submit(cmd, "source", trace_frame, g_commands.size(), motion_seal);
        hse_submitted(hse_submission);
        rb::add(profile, rb::queue_submit);
    }
    {
        const GifWork::Scope detail(GifWork::release);
        wt::Scope s(wt::kSubmit);  // the releases belong to the submit's cost (wgpu frees the recorded commands here)
        wgpuCommandBufferRelease(cmd);
        wgpuCommandEncoderRelease(enc);
    }
    rb::elapsed(profile, rb::finish_submit_ns, finish_from);
    if (wt::g_on) --wt::g_calls[wt::kSubmit];
    if (card_work) hw::scene_submitted();
    hw::memlog_tick(g_instance, g_queue, frame_count());  // PS2_GPU_MEMLOG=<n>
    if (measure) {
        wt::Scope s(wt::kCopy);
        g_query_pending = true;
        WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
        cb.mode = WGPUCallbackMode_AllowProcessEvents;
        cb.callback = query_mapped;
        wgpuBufferMapAsync(g_query_read, WGPUMapMode_Read, 0, 16, cb);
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
    g_clut_loads = 0;
}

bool readback_log_enabled() {
    static const bool enabled = std::getenv("PS2_READBACK_LOG") != nullptr;
    return enabled;
}

bool log_slow_readback(double ms) {
    if (ms < 10.0) return false;
    static std::uint64_t slow_reads = 0;
    ++slow_reads;
    return slow_reads <= 20 || slow_reads % 100 == 0;
}

bool read_back(WGPUBuffer source, std::uint64_t bytes, void *out, std::uint64_t offset = 0, bool pending_commands = false, rb::Token profile = {}, PageKey *copy_key = nullptr) {
    { rb::Scope draining(profile, rb::gpu_drain_before_ns); post::drain(); }
    const bool diagnose = readback_log_enabled();
    const auto started = diagnose ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    const auto stamp_revision = [&] {
        if (!copy_key) return;
        const auto encoded = page_key(copy_key->offset, copy_key->bytes);
        copy_key->epoch = encoded.epoch;
        copy_key->revision = encoded.revision;
    };
    if (pending_commands) {
        { rb::Scope submitting(profile, rb::gpu_submit_ns); submit(nullptr, 0, {source, g_readback, offset, bytes}); }
        stamp_revision(); // encoded copy, before waiting/pumping the submitted job
        { rb::Scope draining(profile, rb::gpu_drain_after_ns); post::drain(); } // still precedes MapAsync
    } else {
        g_live_submissions.admit();
        WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
        if (source == g_vram) hw::export_dirty_surfaces(enc);
        wgpuCommandEncoderCopyBufferToBuffer(enc, source, offset, g_readback, 0, bytes);
        WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
        require_live_device();
        stamp_revision();
        g_live_submissions.submit(cmd);
        wgpuCommandBufferRelease(cmd);
        wgpuCommandEncoderRelease(enc);
    }
    struct Result { bool done = false, success = false; } result;
    WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    cb.mode = WGPUCallbackMode_AllowProcessEvents;
    cb.callback = [](WGPUMapAsyncStatus status, WGPUStringView, void *flag, void *) {
        auto &r = *static_cast<Result *>(flag);
        r.success = status == WGPUMapAsyncStatus_Success;
        if (!r.success) std::fprintf(stderr, "[gpu] map failed %d\n", static_cast<int>(status));
        r.done = true;
    };
    const auto submitted = diagnose ? std::chrono::steady_clock::now() : started;
    cb.userdata1 = &result;
    wt::Scope s(wt::kWait);
    const auto map_from = rb::clock_ns(profile);
    rb::add(profile, rb::physical_maps);
    rb::add(profile, rb::physical_map_bytes, bytes);
    wgpuBufferMapAsync(g_readback, WGPUMapMode_Read, 0, bytes, cb);
    while (!result.done) { rb::Scope polling(profile, rb::pump_ns); pump(); }
    rb::elapsed(profile, rb::sync_map_wait_ns, map_from);
    const auto copy_from = rb::clock_ns(profile);
    const auto ready = diagnose ? std::chrono::steady_clock::now() : started;
    const void *mapped = result.success ? wgpuBufferGetConstMappedRange(g_readback, 0, bytes) : nullptr;
    if (mapped) std::memcpy(out, mapped, bytes);
    else rb::add(profile, result.success ? rb::sync_null_map : rb::sync_map_failure);
    if (result.success) wgpuBufferUnmap(g_readback);
    rb::elapsed(profile, rb::copy_unmap_ns, copy_from);
    if (diagnose && log_slow_readback(std::chrono::duration<double, std::milli>(ready - started).count())) std::fprintf(stderr, "[readback] sync frame %llu bytes %llu: encode/submit %.3f ms, map-wait %.3f ms, copy %.3f ms\n",
        static_cast<unsigned long long>(frame_count()), static_cast<unsigned long long>(bytes),
        std::chrono::duration<double, std::milli>(submitted - started).count(),
        std::chrono::duration<double, std::milli>(ready - submitted).count(),
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - ready).count());
    return mapped != nullptr;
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

// The shader's picture of a memory format: base address, pages per row, swizzle table, packed layout bits, pixel mask (what fmt_of in source_memory.wgsl used to compute per tile pass).
void fmt_words(std::uint32_t psm, std::uint32_t bp, std::uint32_t bw, std::uint32_t *out) {
    constexpr std::uint32_t kOff32 = 0, kOffZ32 = 2048, kOff16 = 4096, kOff16S = 8192, kOffZ16 = 12288, kOffZ16S = 16384, kOff8 = 20480, kOff4 = 28672;
    std::uint32_t pws = 6, phs = 5, table = kOff32, amask = 0, nbit = 0, fixed = 0, mask = 0xFFFFFFFFu;
    switch (psm) {
    case 0x30: table = kOffZ32; break;
    case 0x31: table = kOffZ32; mask = 0xFFFFFFu; break;
    case 0x01: mask = 0xFFFFFFu; break;
    case 0x02: phs = 6; table = kOff16; amask = 2; mask = 0xFFFFu; break;
    case 0x0A: phs = 6; table = kOff16S; amask = 2; mask = 0xFFFFu; break;
    case 0x32: phs = 6; table = kOffZ16; amask = 2; mask = 0xFFFFu; break;
    case 0x3A: phs = 6; table = kOffZ16S; amask = 2; mask = 0xFFFFu; break;
    case 0x13: pws = 7; phs = 6; table = kOff8; amask = 3; mask = 0xFFu; break;
    case 0x14: pws = 7; phs = 7; table = kOff4; amask = 3; nbit = 1; mask = 0xFu; break;
    case 0x1B: fixed = 24; mask = 0xFFu; break;
    case 0x24: fixed = 24; mask = 0xFu; break;
    case 0x2C: fixed = 28; mask = 0xFu; break;
    default: break;
    }
    out[0] = bp * 256u;
    out[1] = std::max(1u, (bw * 64u) >> pws);
    out[2] = table;
    out[3] = pws | (phs << 4) | (amask << 8) | (nbit << 10) | (fixed << 11);
    out[4] = mask;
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
    w[22] = g_clut_slot;
    w[23] = z_max(zpsm);
    w[24] = 0xFFFFFFFFu;
    fmt_words(w[14], w[12], w[13], w + 25);
    fmt_words(w[3], w[1], w[2], w + 30);
    fmt_words(w[6], w[5], w[2], w + 35);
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
    std::uint32_t bp[7], bw[7];
    mip_levels(c, bp, bw);
    for (int n = 1; n <= 6; ++n) m[n] = bp[n] | (bw[n] << 14);
    return mip_top_of(m);
}

// The bytes the mip levels 1 to `top` of a setup span (the base texture is cache.tex, the region of setup words 12 to 14).
Range mip_range(const std::uint32_t *setup, const std::uint32_t *mip, std::uint32_t top) {
    Range r;
    const std::uint32_t tw = setup[15] & 0xFFu, th = setup[15] >> 8;
    for (std::uint32_t n = 1; n <= top; ++n) {
        const std::uint32_t lw = tw > n ? tw - n : 0u, lh = th > n ? th - n : 0u;
        const int w = std::max(1 << lw, static_cast<int>((setup[18] >> 16) >> n) + 1), h = std::max(1 << lh, static_cast<int>((setup[19] >> 16) >> n) + 1);
        const Range level = region(mip[n] & 0x3FFFu, (mip[n] >> 14) & 0x3Fu, setup[14], 0, 0, w - 1, h - 1);
        r.add(level.lo, level.hi);
    }
    return r;
}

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
void exact_selftest() {
    std::uint64_t seed = 0x9E3779B97F4A7C15ull;
    const auto rnd = [&seed](std::uint32_t n) {
        seed ^= seed << 13;
        seed ^= seed >> 7;
        seed ^= seed << 17;
        return static_cast<std::uint32_t>((seed >> 11) % n);
    };
    const std::uint32_t saved_scale = g_scale;
    int failures = 0, sprites = 0, joined = 0, kept_out = 0, false_alarms = 0;
    for (int round = 0; round < 6000; ++round) {
        g_scale = 1 + rnd(3);
        reset_batch();
        std::uint32_t setup[kSetupWords] = {};
        const std::uint32_t tw = 5 + rnd(4), th = 5 + rnd(4), wms = rnd(4), wmt = rnd(4);
        const bool bilinear = rnd(2) != 0;
        setup[0] = 2u | 16u | (bilinear ? 16384u : 0u);
        setup[1] = 32u * rnd(3);
        setup[2] = 1u << (1 + rnd(3));
        setup[3] = PSMCT32;
        setup[7] = (wms << 24) | (wmt << 26);
        setup[12] = setup[1] + 32u * rnd(4);
        setup[13] = 1u << rnd(4);
        setup[14] = PSMCT32;
        setup[15] = tw | (th << 8);
        const auto bounds = [&](std::uint32_t mode, std::uint32_t bits, std::uint32_t &lo, std::uint32_t &hi) {
            const std::uint32_t size = 1u << bits;
            if (mode == 2) {
                lo = rnd(size / 2);
                hi = lo + rnd(size / 2);
            } else {
                lo = rnd(size);
                hi = rnd(size);
            }
        };
        std::uint32_t minu, maxu, minv, maxv;
        bounds(wms, tw, minu, maxu);
        bounds(wmt, th, minv, maxv);
        setup[18] = minu | (maxu << 16);
        setup[19] = minv | (maxv << 16);
        fmt_words(setup[14], setup[12], setup[13], setup + 25);
        fmt_words(setup[3], setup[1], setup[2], setup + 30);
        Batch &b = g_batch;
        b.setups.assign(setup, setup + kSetupWords);
        std::vector<std::uint32_t> written;
        const auto wrap = [&](std::uint32_t mode, int t, int size, std::uint32_t lo, std::uint32_t hi) {
            switch (mode) {
            case 0: return t & (size - 1);
            case 1: return std::clamp(t, 0, size - 1);
            case 2: return std::clamp(t, static_cast<int>(lo), static_cast<int>(hi));
            default: return static_cast<int>((static_cast<std::uint32_t>(t) & lo) | hi);
            }
        };
        const int count = 2 + static_cast<int>(rnd(6));
        for (int n = 0; n < count; ++n) {
            const int w = 1 + static_cast<int>(rnd(12)), h = 1 + static_cast<int>(rnd(6));
            const float x0 = static_cast<float>(rnd(100)) + 0.25f * static_cast<float>(rnd(4)), y0 = static_cast<float>(rnd(50)) + 0.25f * static_cast<float>(rnd(4));
            const float ratios[] = {1.0f, 1.0f, 2.0f, 0.5f, 1.5f, 0.75f, 3.0f};
            const float rw = ratios[rnd(7)], rh = ratios[rnd(7)];
            const float u0 = static_cast<float>(rnd((1u << tw) * 16u)) + (rnd(2) ? 8.0f : 0.0f), v0 = static_cast<float>(rnd((1u << th) * 16u)) + (rnd(2) ? 8.0f : 0.0f);
            const float u1 = u0 + std::floor(static_cast<float>(w) * rw * 16.0f), v1 = v0 + std::floor(static_cast<float>(h) * rh * 16.0f);
            const int minx = static_cast<int>(std::ceil(x0)), miny = static_cast<int>(std::ceil(y0)), maxx = static_cast<int>(std::ceil(x0 + static_cast<float>(w))) - 1, maxy = static_cast<int>(std::ceil(y0 + static_cast<float>(h))) - 1;
            if (minx > maxx || miny > maxy) continue;
            std::uint32_t rec[kPrimWords] = {};
            const float geometry[4] = {x0, y0, static_cast<float>(w), static_cast<float>(h)}, uv[6] = {u0, v0, 1.0f, u1, v1, 1.0f};
            rec[1] = 1;
            std::memcpy(rec + 4, geometry, sizeof geometry);
            std::memcpy(rec + 15, uv, sizeof uv);
            // what the draw program reads: floats as in shade_at, every sub-sample position and the whole position of the pixel (the nearest read of a sprite that is not scaled)
            std::vector<int> us[2];
            int actual_lo[2] = {1 << 30, 1 << 30}, actual_hi[2] = {-(1 << 30), -(1 << 30)};
            for (int axis = 0; axis < 2; ++axis) {
                const float origin = geometry[axis], d = geometry[2 + axis], a = uv[axis], bb = uv[3 + axis];
                for (int p = axis ? miny : minx; p <= (axis ? maxy : maxx); ++p)
                    for (std::uint32_t j = 0; j <= g_scale; ++j) {
                        const float centre = g_scale > 1 ? 0.5f / static_cast<float>(g_scale) - 0.5f : 0.0f;
                        const float position = j == g_scale ? static_cast<float>(p) : static_cast<float>(p) + static_cast<float>(j) / static_cast<float>(g_scale) + centre;
                        const float t = d != 0.0f ? (position - origin) / d : 0.0f;
                        for (const bool fused : {false, true}) {
                            const float u = (fused ? std::fma(bb - a, t, a) : a + (bb - a) * t) / 16.0f;
                            const int first = static_cast<int>(std::floor(bilinear ? u - 0.5f : u));
                            for (const int tap : {first, first + (bilinear ? 1 : 0)}) {
                                us[axis].push_back(tap);
                                actual_lo[axis] = std::min(actual_lo[axis], tap);
                                actual_hi[axis] = std::max(actual_hi[axis], tap);
                            }
                        }
                    }
            }
            int lo[2], hi[2];
            if (!sprite_taps(rec, setup, minx, miny, maxx, maxy, lo, hi)) {
                ++failures;
                std::fprintf(stderr, "[exact-selftest] FAIL: sprite_taps gives nothing for a textured sprite\n");
                continue;
            }
            for (int axis = 0; axis < 2; ++axis)
                if (actual_lo[axis] < lo[axis] || actual_hi[axis] > hi[axis]) {
                    ++failures;
                    std::fprintf(stderr, "[exact-selftest] FAIL: axis %d reads %d..%d, sprite_taps says %d..%d (scale %u, bilinear %d, d %g, u %g..%g)\n", axis, actual_lo[axis], actual_hi[axis], lo[axis], hi[axis], g_scale, bilinear, geometry[2 + axis], uv[axis], uv[3 + axis]);
                }
            std::vector<std::uint32_t> reads;
            for (const int v : us[1])
                for (const int u : us[0])
                    reads.push_back(address32(setup[12], setup[13], static_cast<std::uint32_t>(wrap(wms, u, 1 << tw, minu, maxu)), static_cast<std::uint32_t>(wrap(wmt, v, 1 << th, minv, maxv))) / 4);
            bool hazard = false;
            for (const std::uint32_t word : reads) hazard = hazard || std::find(written.begin(), written.end(), word) != written.end();
            ++sprites;
            if (!b.prims.empty()) {
                Range span;
                if (exact_clear(rec, setup, minx, miny, maxx, maxy, span)) {
                    ++joined;
                    if (hazard) {
                        ++failures;
                        std::fprintf(stderr, "[exact-selftest] FAIL: a sprite joined the batch although it reads a word an earlier sprite writes (round %d)\n", round);
                    }
                } else {
                    ++kept_out;
                    if (!hazard) ++false_alarms;
                    reset_batch();
                    b.setups.assign(setup, setup + kSetupWords);
                    written.clear();
                }
            }
            rec[0] = 0;
            rec[2] = static_cast<std::uint32_t>(minx) | (static_cast<std::uint32_t>(miny) << 16);
            rec[3] = static_cast<std::uint32_t>(maxx) | (static_cast<std::uint32_t>(maxy) << 16);
            b.prims.append(rec, kPrimWords);
            exact_follow(rec, setup);
            for (int y = miny; y <= maxy; ++y)
                for (int x = minx; x <= maxx; ++x) written.push_back(address32(setup[1], setup[2], static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y)) / 4);
        }
    }
    reset_batch();
    g_scale = saved_scale;
    std::fprintf(stderr, "[exact-selftest] %s: %d sprites asked about, %d joined, %d kept out (%d of them with no shared word), %d failures\n", failures ? "FAIL" : "PASS", sprites, joined, kept_out, false_alarms, failures);
}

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
// v29.0.1.1 C API cannot create/export/attach a pipeline cache (cache: None in
// wgpu-native). Driver-internal caches, if any, are not an application contract.
static bool backend_order(std::string requested, bool windows, std::vector<BackendTry> &order) {
    order.clear();
    for (char &c : requested) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (requested == "vulkan") order.push_back({WGPUInstanceBackend_Vulkan, "Vulkan"});
    else if (requested == "dx12" || requested == "d3d12") order.push_back({WGPUInstanceBackend_DX12, "Direct3D 12"});
    else if (!requested.empty()) return false;
    else if (windows) {
        order.push_back({WGPUInstanceBackend_Vulkan, "Vulkan"});
        order.push_back({WGPUInstanceBackend_DX12, "Direct3D 12"});
    } else order.push_back({WGPUInstanceBackend_Primary, "the best API"});
    return true;
}

static bool prepare_surface(const SurfaceTarget &target);
static bool window_scene_extents_fit(std::uint32_t width, std::uint32_t height, int percent);

static bool surface_capabilities(WGPUAdapter adapter, WGPUSurfaceCapabilities &caps) {
    const auto status = wgpuSurfaceGetCapabilities(g_surface, adapter, &caps);
    if (status == WGPUStatus_Success && caps.formatCount && caps.presentModeCount &&
        (caps.usages & WGPUTextureUsage_RenderAttachment)) return true;
    std::fprintf(stderr, "[gpu] surface incompatible: capabilities status=%d formats=%zu presentModes=%zu usages=%llu\n",
                 int(status), caps.formatCount, caps.presentModeCount, static_cast<unsigned long long>(caps.usages));
    return false;
}

// A failed graphics API candidate releases all of its startup resources.
// Headless renderer tests can explicitly request a CPU WGPU device.
static bool open_backend(std::uint32_t backends, const char *name, const std::string &dxc_dll, const SurfaceTarget *target = nullptr) {
    const bool software_probe = !target && std::getenv("PS2_GPU_FALLBACK") != nullptr;
    WGPUInstanceExtras extras = {};
    extras.chain.sType = static_cast<WGPUSType>(WGPUSType_InstanceExtras);
    extras.backends = backends;
    // Direct3D 12 turns the WGSL into HLSL and compiles that: with Microsoft's DXC (dxcompiler.dll + dxil.dll) or, without it, with the
    // old FXC that comes with Windows. A non-empty dxc_dll is the full path of dxcompiler.dll (dxil.dll sits beside it).
    if (!dxc_dll.empty()) {
        extras.dx12ShaderCompiler = WGPUDx12Compiler_Dxc;
        extras.dxcPath = WGPUStringView{dxc_dll.data(), dxc_dll.size()};
    } else {
        extras.dx12ShaderCompiler = WGPUDx12Compiler_Fxc;
    }
    WGPUInstanceDescriptor id = WGPU_INSTANCE_DESCRIPTOR_INIT;
    id.nextInChain = &extras.chain;
    if (os::env("PS2_GPU_WGPU_LOG")=="1") {
        wgpuSetLogCallback(+[](WGPULogLevel level,WGPUStringView message,void *) {
            if (!message.data) return;
            const auto length=message.length==WGPU_STRLEN ? std::strlen(message.data) : message.length;
            std::fprintf(stderr,"[wgpu] level=%u %.*s\n",unsigned(level),
                int(std::min<std::size_t>(length,4096)),message.data);
        },nullptr);
        wgpuSetLogLevel(WGPULogLevel_Warn);
    }
    g_instance = wgpuCreateInstance(&id);
    if (!g_instance) {
        std::fprintf(stderr, "[gpu] %s: no instance\n", name);
        return false;
    }
    WGPUAdapter adapter = nullptr;
    const auto give_up = [&] {
        if (g_device) wgpuDeviceRelease(g_device);
        if (adapter) wgpuAdapterRelease(adapter);
        if (g_surface) wgpuSurfaceRelease(g_surface);
        wgpuInstanceRelease(g_instance);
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
    bool adapter_done = false;
    WGPURequestAdapterOptions options = WGPU_REQUEST_ADAPTER_OPTIONS_INIT;
    options.powerPreference = std::getenv("PS2_GPU_LOW_POWER") ? WGPUPowerPreference_LowPower : WGPUPowerPreference_HighPerformance;
    options.forceFallbackAdapter = software_probe;
    options.compatibleSurface = g_surface;
    WGPURequestAdapterCallbackInfo acb = WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
    acb.mode = WGPUCallbackMode_AllowSpontaneous;
    acb.callback = [](WGPURequestAdapterStatus status, WGPUAdapter a, WGPUStringView message, void *out, void *done) {
        if (status == WGPURequestAdapterStatus_Success) *static_cast<WGPUAdapter *>(out) = a;
        else std::fprintf(stderr, "[gpu] adapter request failed (%d): %.*s\n", static_cast<int>(status),
                          static_cast<int>(message.data ? (message.length == WGPU_STRLEN ? std::strlen(message.data) : message.length) : 0), message.data ? message.data : "");
        *static_cast<bool *>(done) = true;
    };
    acb.userdata1 = &adapter;
    acb.userdata2 = &adapter_done;
    wgpuInstanceRequestAdapter(g_instance, &options, acb);
    while (!adapter_done) pump();
    if (!adapter) {
        std::fprintf(stderr, "[gpu] no adapter for %s\n", name);
        return give_up();
    }
    bool selected_dx12 = false;
    g_vendor_id = 0;
    WGPUAdapterInfo info = WGPU_ADAPTER_INFO_INIT;
    if (wgpuAdapterGetInfo(adapter, &info) != WGPUStatus_Success) {
        std::fprintf(stderr, "[gpu] cannot verify selected adapter/backend for %s\n", name);
        return give_up();
    }
    {
        // Instance masks must not be mistaken for the actually selected API.
        if ((backends == WGPUInstanceBackend_Vulkan && info.backendType != WGPUBackendType_Vulkan) ||
            (backends == WGPUInstanceBackend_DX12 && info.backendType != WGPUBackendType_D3D12)) {
            std::fprintf(stderr, "[gpu] %s request selected a different API (%d): refusing backend substitution\n", name, static_cast<int>(info.backendType));
            wgpuAdapterInfoFreeMembers(info);
            return give_up();
        }
        selected_dx12 = info.backendType == WGPUBackendType_D3D12;
        g_vendor_id = info.vendorID;
        g_discrete_adapter = info.adapterType == WGPUAdapterType_DiscreteGPU;
        const char *api = info.backendType == WGPUBackendType_Vulkan ? "Vulkan" : info.backendType == WGPUBackendType_D3D12 ? "Direct3D 12" : info.backendType == WGPUBackendType_Metal ? "Metal" : "other";
        g_shader_backend = info.backendType == WGPUBackendType_Vulkan ? "vulkan" : selected_dx12 ? "dx12" : info.backendType == WGPUBackendType_Metal ? "metal" : "other";
        const bool software = info.adapterType == WGPUAdapterType_CPU;
        if (software && !software_probe)
            std::fprintf(stderr, "[gpu] %s CPU adapter refused (%.*s): native graphics requires a hardware adapter\n",
                name, static_cast<int>(info.device.length), info.device.data);
        else
            std::fprintf(stderr, "[gpu] %.*s (%.*s) on %s%s\n", static_cast<int>(info.device.length), info.device.data, static_cast<int>(info.description.length), info.description.data, api, software ? " (software adapter)" : "");
        wgpuAdapterInfoFreeMembers(info);
        if (software && !software_probe) return give_up();
    }
    if (g_surface) {
        WGPUSurfaceCapabilities caps = WGPU_SURFACE_CAPABILITIES_INIT;
        const bool compatible = surface_capabilities(adapter, caps);
        wgpuSurfaceCapabilitiesFreeMembers(caps);
        if (!compatible) return give_up();
    }
    WGPULimits supported = WGPU_LIMITS_INIT;
    if (wgpuAdapterGetLimits(adapter, &supported) != WGPUStatus_Success) {
        std::fprintf(stderr, "[gpu] cannot query adapter limits\n");
        return give_up();
    }
    WGPULimits limits = WGPU_LIMITS_INIT;
    limits.maxStorageBufferBindingSize = supported.maxStorageBufferBindingSize;
    limits.maxBufferSize = supported.maxBufferSize;
    limits.maxTextureDimension2D = supported.maxTextureDimension2D;
    WGPUDeviceDescriptor dd = WGPU_DEVICE_DESCRIPTOR_INIT;
    dd.requiredLimits = &limits;
    WGPUFeatureName features[2];
    g_timestamps = wgpuAdapterHasFeature(adapter, WGPUFeatureName_TimestampQuery);
    if (g_timestamps) features[dd.requiredFeatureCount++] = WGPUFeatureName_TimestampQuery;
    if (wgpuAdapterHasFeature(adapter, WGPUFeatureName_DualSourceBlending)) features[dd.requiredFeatureCount++] = WGPUFeatureName_DualSourceBlending;  // exact native scene alpha when the adapter provides it
    dd.requiredFeatures = features;
    dd.uncapturedErrorCallbackInfo.callback = on_error;
    dd.deviceLostCallbackInfo = WGPU_DEVICE_LOST_CALLBACK_INFO_INIT;
    dd.deviceLostCallbackInfo.mode = WGPUCallbackMode_AllowSpontaneous;
    dd.deviceLostCallbackInfo.callback = on_device_lost;
    bool device_done = false;
    WGPURequestDeviceCallbackInfo dcb = WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
    dcb.mode = WGPUCallbackMode_AllowSpontaneous;
    dcb.callback = [](WGPURequestDeviceStatus status, WGPUDevice d, WGPUStringView message, void *out, void *done) {
        if (status == WGPURequestDeviceStatus_Success) *static_cast<WGPUDevice *>(out) = d;
        else std::fprintf(stderr, "[gpu] device: %.*s\n", static_cast<int>(message.length), message.data);
        *static_cast<bool *>(done) = true;
    };
    dcb.userdata1 = &g_device;
    dcb.userdata2 = &device_done;
    wgpuAdapterRequestDevice(adapter, &dd, dcb);
    while (!device_done) pump();
    if (!g_device) {
        std::fprintf(stderr, "[gpu] no device on %s\n", name);
        return give_up();
    }
    if (wgpuDeviceGetLimits(g_device, &g_video_limits) != WGPUStatus_Success) {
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
        const bool dx12 = (candidate.backends & WGPUInstanceBackend_DX12) != 0;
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
        std::fprintf(stderr, "[gpu] shader route: WGSL -> SPIR-V -> Vulkan driver (no FXC/DXC); application pipeline cache unavailable in wgpu-native C API\n");
    return true;
}

// The pinned wgpu-native error scopes are shared by all threads on the
// device. Only the startup owner pushes/pops them, around both compilers.
// A validation error can return a non-null error pipeline, not just nullptr.
struct ShaderStartupScopes {
    ShaderStartupScopes() {
        wgpuDevicePushErrorScope(g_device, WGPUErrorFilter_OutOfMemory);
        wgpuDevicePushErrorScope(g_device, WGPUErrorFilter_Validation);
    }
    ~ShaderStartupScopes() { finish(); }

    bool finish() noexcept {
        while (remaining) {
            --remaining;
            struct Result {
                std::atomic<bool> done{false};
                bool failed = false;
            } result;
            WGPUPopErrorScopeCallbackInfo callback = WGPU_POP_ERROR_SCOPE_CALLBACK_INFO_INIT;
            callback.mode = WGPUCallbackMode_AllowSpontaneous;
            callback.userdata1 = &result;
            callback.callback = [](WGPUPopErrorScopeStatus status, WGPUErrorType type, WGPUStringView message, void *data, void *) {
                auto &result = *static_cast<Result *>(data);
                result.failed = status != WGPUPopErrorScopeStatus_Success || type != WGPUErrorType_NoError;
                if (result.failed) {
                    std::fprintf(stderr, "[gpu] shader compilation error (status %d, type %d): %.*s\n",
                                 static_cast<int>(status), static_cast<int>(type),
                                 message.data ? static_cast<int>(message.length == WGPU_STRLEN ? std::strlen(message.data) : message.length) : 0,
                                 message.data ? message.data : "");
                }
                result.done.store(true, std::memory_order_release);
            };
            wgpuDevicePopErrorScope(g_device, callback);
            while (!result.done.load(std::memory_order_acquire)) pump();
            failed |= result.failed;
        }
        return !failed;
    }
private:
    unsigned remaining = 2;
    bool failed = false;
};


static bool prepare_rgb24_band_pipelines() {
    auto &painter=g_ordered_rgb24.painter;
    if (painter.band_pipelines_ready(g_device)) return true;
    const auto start=hitch::Clock::now();
    // Error scopes are device-global during play, including the submit worker.
    bool ready = false;
    try { ready=painter.init(g_device) && painter.init_scene_pipeline(); }
    catch (const std::bad_alloc &) {}
    if (!ready) painter.reset();
    std::fprintf(stderr,"[native-rgb24-pipelines] owner=first-band result=%s ms=%.3f\n",
        ready ? "ready" : "fallback",hitch::ms_since(start));
    return ready;
}

bool init(Mode m, const SurfaceTarget *target) {
    authored_scene::wide_geometry_owner.store(false,std::memory_order_release);
    if (m == Mode::off) return false;
    scene_rgb_reset();
    g_ordered_rgb24.reset_device();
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
    reset_downloads(true);
    page_cache_resource_changed();
    g_download_page.owner = std::this_thread::get_id();
    (void)page_cache_enabled(); // validate once, including unsupported native routes
    stat::init();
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
        g_hd.enable_original_tracking(true);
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
    g_queue = wgpuDeviceGetQueue(g_device);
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
    // SCALE is the cold GS VRAM/scratch layout and shader specialization, not
    // the native raster density. Only an explicit headless diagnostic can change it.
    int requested_scale = 1;
    const char *explicit_scale = target ? nullptr : std::getenv("PS2_SCALE");
    if (explicit_scale && !native_video::decimal(explicit_scale, native_video::kMaxScale, requested_scale)) {
        std::fprintf(stderr, "[video] headless PS2_SCALE must be an integer in 1..%d\n", native_video::kMaxScale);
        return false;
    }
    const int limit = native_video::supported_scale(g_video_limits.maxStorageBufferBindingSize, g_video_limits.maxBufferSize);
    g_scale = static_cast<std::uint32_t>(requested_scale);
    static_assert(kMemorySize == (4u << 20), "native_video resource math follows GS memory size");
    const auto required = native_video::resources(requested_scale);
    if (!native_video::supports_scale(requested_scale, g_video_limits.maxStorageBufferBindingSize, g_video_limits.maxBufferSize)) {
        std::fprintf(stderr, "[video] GS compatibility grid %dx requires scratch %llu bytes and VRAM/readback %llu bytes each; granted storage %llu, max buffer %llu. Highest GS scale fitting these bounds: %dx; refusing silent fallback\n",
                     requested_scale, static_cast<unsigned long long>(required.scratch), static_cast<unsigned long long>(required.vram),
                     static_cast<unsigned long long>(g_video_limits.maxStorageBufferBindingSize), static_cast<unsigned long long>(g_video_limits.maxBufferSize),
                     limit);
        return false;
    }
    std::fprintf(stderr, "[video] GS compatibility grid %ux (%s); VRAM %llu, scratch %llu bytes; granted storage %llu, buffer %llu, texture2D %u\n",
                 g_scale, explicit_scale ? "headless PS2_SCALE" : "canonical", static_cast<unsigned long long>(required.vram),
                 static_cast<unsigned long long>(required.scratch),
                 static_cast<unsigned long long>(g_video_limits.maxStorageBufferBindingSize), static_cast<unsigned long long>(g_video_limits.maxBufferSize),
                 g_video_limits.maxTextureDimension2D);
    // PS2_SHARP_2D: how upscaled 2D art (text, icons, menus) is filtered, see SHARP in source_memory.wgsl: 0 plain bilinear, 1 sharp (the
    // default), 2 sharpest
    if (const char *sharp = std::getenv("PS2_SHARP_2D")) g_sharp_2d = std::clamp<std::uint32_t>(static_cast<std::uint32_t>(std::atoi(sharp)), 0u, 2u);
    g_copy_words = (1u << 20) * g_scale * g_scale;
    g_field_words = (1u << 19) * g_scale * g_scale;
    g_vram = make_buffer(static_cast<std::uint64_t>(kMemorySize) * g_scale * g_scale, WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst);
    std::vector<std::uint32_t> tables;
    swizzle_tables(tables);
    g_swizzle = tables;
    // Fixed-frame diagnostics retain synchronous replacement timing. The
    // windowed player can display original art while optional HD files arrive.
    const auto hd_loading = target ? at1::hd::Consumer::UserHdLoading::background :
                                                           at1::hd::Consumer::UserHdLoading::immediate;
    if (!early_locale) configure_hd(hd_loading);
    if (!os::env("PS2_EXACT_SELFTEST").empty()) exact_selftest();
    g_tables = make_buffer(tables.size() * 4, WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
    wgpuQueueWriteBuffer(g_queue, g_tables, 0, tables.data(), tables.size() * 4);
    g_clut = make_buffer(static_cast<std::uint64_t>(kClutSlots) * kClutEntries * 4, WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst);
    hw::source_memory_written(); // new physical palette/packed allocation; old latch proofs are not transferable
    g_scratch = make_buffer((static_cast<std::uint64_t>(g_copy_words) + 2ull * g_field_words) * 4,
                            WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst);
    g_cache = make_buffer(static_cast<std::uint64_t>(kCacheWords) * 4, WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
    reset_source_identities();
    g_cache_copy.assign(kCacheWords, 0);
    g_readback = make_buffer(static_cast<std::uint64_t>(g_copy_words) * 4, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
    if (g_timestamps) {
        WGPUQuerySetDescriptor qd = WGPU_QUERY_SET_DESCRIPTOR_INIT;
        qd.type = WGPUQueryType_Timestamp;
        qd.count = 2;
        g_queries = wgpuDeviceCreateQuerySet(g_device, &qd);
        g_query_resolve = make_buffer(16, WGPUBufferUsage_QueryResolve | WGPUBufferUsage_CopySrc);
        g_query_read = make_buffer(16, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
    }

    WGPUBindGroupLayoutEntry le[7] = {};
    const WGPUBufferBindingType types[7] = {WGPUBufferBindingType_Storage, WGPUBufferBindingType_ReadOnlyStorage, WGPUBufferBindingType_Uniform,
                                            WGPUBufferBindingType_ReadOnlyStorage, WGPUBufferBindingType_Storage, WGPUBufferBindingType_Storage,
                                            WGPUBufferBindingType_ReadOnlyStorage};
    for (int i = 0; i < 7; ++i) {
        le[i] = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
        le[i].binding = static_cast<std::uint32_t>(i);
        le[i].visibility = WGPUShaderStage_Compute;
        le[i].buffer.type = types[i];
        le[i].buffer.hasDynamicOffset = i == 2;
        le[i].buffer.minBindingSize = i == 2 ? kParamStride : 0;
    }
    WGPUBindGroupLayoutDescriptor ld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    ld.entryCount = 7;
    ld.entries = le;
    g_layout = wgpuDeviceCreateBindGroupLayout(g_device, &ld);
    WGPUPipelineLayoutDescriptor pld = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    pld.bindGroupLayoutCount = 1;
    pld.bindGroupLayouts = &g_layout;
    g_pipeline_layout = wgpuDeviceCreatePipelineLayout(g_device, &pld);

    // Source transfers and native canvas composition share a conversion ABI.
    WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
    source.code = view(kSourceMemoryShader);
    WGPUShaderModuleDescriptor md = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    md.nextInChain = &source.chain;
    const bool uses_dxc = g_dx12_compiler && std::strcmp(g_dx12_compiler, "DXC") == 0;
    const auto compile_start = std::chrono::steady_clock::now();
    // wgpu normally adds its own run-time checks to the shader: every buffer index clamped where the graphics API does not
    // bound it already, and a counter in every loop that breaks out after very many rounds. source_memory.wgsl keeps its indices inside
    // its buffers itself (the explicit bounds there) and all its loops end, so PS2_GPU_TRUSTED=1 makes
    // the built-in draw program without them (wgpu-native's wgpuDeviceCreateShaderModuleTrusted). On by default only for Intel graphics on Windows (trusted.hpp), where it was measured (a laptop).
#ifdef _WIN32
    const bool is_windows = true;
#else
    const bool is_windows = false;
#endif
    const char *trusted_why = "";
    const bool trusted = trusted_shader(g_vendor_id, is_windows, os::env("PS2_GPU_TRUSTED"), &trusted_why);
    if (trusted) std::fprintf(stderr, "[gpu] draw program without wgpu's run-time checks (%s)\n", trusted_why);
    // All compiler lanes join before this module can be released.
    const auto module = std::unique_ptr<std::remove_pointer_t<WGPUShaderModule>, decltype([](WGPUShaderModule value) {
        wgpuShaderModuleRelease(value);
    })>(
        trusted ? wgpuDeviceCreateShaderModuleTrusted(g_device, &md, WGPUShaderRuntimeChecks_None) : wgpuDeviceCreateShaderModule(g_device, &md));
    if (!module) {
        std::fprintf(stderr, "[gpu] shader module creation failed on %s; refusing partial renderer\n", g_shader_backend);
        throw std::runtime_error("GPU shader module creation failed");
    }
    std::fprintf(stderr, "[shader-startup] backend=%s compiler=%s stage=module ms=%.0f\n", g_shader_backend, g_dx12_compiler ? g_dx12_compiler : "native",
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - compile_start).count());
    if(target) {
        WGPUBufferDescriptor resident=WGPU_BUFFER_DESCRIPTOR_INIT;
        resident.size=std::min<std::uint64_t>(16u<<20,g_video_limits.maxBufferSize/16)&~std::uint64_t(3);
        resident.usage=WGPUBufferUsage_CopySrc|WGPUBufferUsage_CopyDst;
        if(resident.size>=1u<<20) {
            g_texture_resident.buffer=wgpuDeviceCreateBuffer(g_device,&resident);
            if(g_texture_resident.buffer)g_texture_resident.capacity=resident.size;
        }
    }
    // Explicit caption groups also work without an editable text table.
    // Compile the material lane when any such group can publish a canvas.
    battle::active = battle::requested(os::env("PS2_AT1_NATIVE_LABELS"),os::env("PS2_AT1_BATTLE_TEXT"),
        os::env("PS2_AT1_NATIVE_BATTLE_NAMES"),os::env("PS2_AT1_NATIVE_BATTLE_COMMANDS"),
        os::env("PS2_AT1_NATIVE_BATTLE_HEADINGS"),os::env("PS2_AT1_NATIVE_BATTLE_STATS"));
    const int scale=static_cast<int>(g_scale);
    const auto make_pipeline = [&module,scale](int entry,bool native_clut=false) {
        WGPUComputePipelineDescriptor cd = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        const char *name=kEntryPoints[entry];
        cd.label = view(name);
        cd.layout = g_pipeline_layout;
        cd.compute.module = module.get();
        cd.compute.entryPoint = view(name);
        WGPUConstantEntry constants[2];
        std::size_t count = 0;
        const auto set = [&](const char *key, double value) {
            constants[count] = WGPU_CONSTANT_ENTRY_INIT;
            constants[count].key = view(key);
            constants[count].value = value;
            ++count;
        };
        set("SCALE", static_cast<double>(scale));
        if(native_clut)set("NATIVE_CLUT",1.0);
        cd.compute.constantCount = count;
        cd.compute.constants = constants;
        const auto start = std::chrono::steady_clock::now();
        WGPUComputePipeline pipeline = wgpuDeviceCreateComputePipeline(g_device, &cd);
        const auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        std::fprintf(stderr, "[shader-startup] backend=%s compiler=%s entry=%s mip=%d ms=%.0f result=%s\n",
                     g_shader_backend, g_dx12_compiler ? g_dx12_compiler : "native", name, 0, ms, pipeline ? "ok" : "failed");
        if (!pipeline)
            std::fprintf(stderr,"[gpu] required source conversion %s failed\n",name);
        return pipeline;
    };

    struct PendingPipelines {
        std::array<WGPUComputePipeline,kPipelines> handles{};
        WGPUComputePipeline native_clut{};
        ~PendingPipelines() {
            for (auto handle:handles) if(handle) wgpuComputePipelineRelease(handle);
            if(native_clut)wgpuComputePipelineRelease(native_clut);
        }
    } pending;
    const bool vulkan=std::strcmp(g_shader_backend,"vulkan")==0;
    std::array<int,kPipelines> jobs{};
    int job_count=0;
    for(int i=0;i<kPipelines;++i)
        if(!native_command(static_cast<Pipeline>(i)))jobs[job_count++]=i;
    std::atomic<int> next_job{0};
    const auto compile = [&] {
        for (int n; (n = next_job.fetch_add(1, std::memory_order_relaxed)) < job_count;) {
            const int entry = jobs[n];
            pending.handles[entry]=make_pipeline(entry);
        }
    };
    ShaderStartupScopes shader_errors;
    {
        struct CompileWorker {
            std::thread thread;
            ~CompileWorker() { if (thread.joinable()) thread.join(); }
        } workers[2];
        // wgpu-hal 29.0.3 keeps one DXC compiler object per device. Microsoft
        // requires creation and use on the same thread, so do not use even the
        // mip worker for DXC. The Vulkan HAL has no shared compiler object or
        // application cache to serialize over. Other backends retain two lanes
        // at most, and only when the mip variant is requested.
        const int worker_count=uses_dxc ? 0 : (vulkan ? 2 : 1);
        for (int i = 0; i < worker_count; ++i) {
            try { workers[i].thread = std::thread(compile); }
            catch (const std::system_error &) {
                std::fprintf(stderr, "[gpu] shader worker unavailable; compiling on remaining startup lanes\n");
                break;
            }
        }
        compile();
    }
    pending.native_clut=make_pipeline(kLoadClut,true);
    const bool no_shader_errors = shader_errors.finish();
    const auto has_pipeline = [&](int entry) { return pending.handles[entry] != nullptr; };
    if (!no_shader_errors || !pending.native_clut || !std::all_of(jobs.begin(), jobs.begin() + job_count, has_pipeline))
        throw std::runtime_error("Required source conversion shader compilation failed");

    for (int i = 0; i < kPipelines; ++i) g_pipelines[i] = std::exchange(pending.handles[i], nullptr);
    if(g_native_clut_pipeline)wgpuComputePipelineRelease(g_native_clut_pipeline);
    g_native_clut_pipeline=std::exchange(pending.native_clut,nullptr);
    std::fprintf(stderr, "[gpu] %d source-memory pipelines compiled in %.0f ms\n", job_count+1, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - compile_start).count());
    ensure_capacity();

    if (window_scene) {
        // Press Start's retail M6 atlas has a distinct RGBA8 additive PSO
        // with the localization pack. Use its exact indexed source only to
        // plan startup; draw admission still verifies live texels and CLUT.
        const auto *title_locale=g_hd.override_source("6a18a63fd2d34991-4d389934a77c9229-00001e24");
        const bool localized_title=title_locale && title_locale->layer==at1::hd::OverrideLayer::localization;
        hw::Context hc{g_device, g_queue, g_vram, g_tables, g_clut, g_layout, g_scale, kSourceMemoryShader, vulkan, localized_title, post::drain, g_discrete_adapter,
            [] { return motion::optional_finish.idle(); }};
        g_pc_scene = hw::scene_init(hc);
        if (!g_pc_scene) throw std::runtime_error("native PC scene initialization failed");
        ShaderStartupScopes authored_errors;
        const auto authored_ready=hw::authored_scene_init(g_device,g_queue);
        if (!authored_errors.finish() || !authored_ready)
            throw std::runtime_error("native scene material pipeline initialization failed");
        if (g_scale==1) {
            ShaderStartupScopes pair_errors;
            auto &pair=g_ordered_rgb24.painter;
            bool ready=false;
            try { ready=pair.init(g_device) && pair.init_scene_pair_pipeline(); }
            catch (const std::bad_alloc &) {}
            if (!pair_errors.finish() || !ready) pair.reset(); // optional: keep original tape
        }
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
        at1::hud_packets::enabled.store(g_hd.tracking(),std::memory_order_release);
    }
    if (!g_hd.tracking()) std::fprintf(stderr,"[native-hud] source shadow unavailable; original HUD retained\n");
    g_mode = m;
    upload_authored_rgb24_scratch = [](std::uint32_t block, std::span<const std::uint8_t> rgb) {
        constexpr unsigned width = 640, height = 32, pitch = width / 64, blocks = pitch * 32;
        if (!g_device || !block || (block & 31u) || block > kMemorySize / 256u - blocks ||
            rgb.size() != width * height * 3 || g_battle_probe.tracking() ||
            (g_hd.enabled() && !g_hd.locale_only_palette_tracking())) return false;
        if (g_pc_scene) {
            // A still-open earlier batch can establish a PC attachment.
            // Resolve it before asking the render owner about this footprint.
            // In particular, don't replace a set of mirrors with an unsupported
            // 640-wide mirror if the scratch bank intersects color or depth.
            flush_all();
            if (!hw::scene_scratch_write_isolated(block * 256u, (block + blocks) * 256u)) return false;
        }
        State transfer{};
        transfer.bitbltbuf = (std::uint64_t(PSMCT24) << 56) | (std::uint64_t(pitch) << 48) | (std::uint64_t(block) << 32);
        transfer.trxreg = width | (std::uint64_t(height) << 32);
        image_begin(transfer);
        g_image.authored_scratch = true;
        image_data_resident(rgb.data(), rgb.size());
        return true;
    };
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
        for (const auto &item:std::span(g_ordered_rgb24.items).first(g_ordered_rgb24.size))
            first=std::max(first,item.before+1);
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

    auto count = width * canvas.height;
    bool compact = false;
    auto pixels = static_cast<std::uint32_t>(g_arena.size());
    // Only an empty native projection can use packed source-memory records.
    // Encode those straight into the existing arena; no late staging
    // allocation that would need to refuse a canvas after scene publication.
    if (!canvas.ink && !canvas.glyph_mode && canvas.ink_layers.empty() && !scene.width) {
        std::uint32_t *out = nullptr;
        const auto sparse = at1::native_ui::encode_pixel_stream(canvas,
            [&](std::size_t words) { out = g_arena.grow(words + 1); out[words] = 0; },
            [&](std::span<const std::uint32_t> words) { out = std::copy(words.begin(), words.end(), out); });
        if (sparse) { count = *sparse; compact = true; }
    }
    if (!compact) {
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
    const auto param = push_params({target.bp, target.bw, std::uint32_t(x), std::uint32_t(canvas.y),
        width, canvas.height, pixels, target.left, target.right, target.top, target.bottom, target.psm,
        canvas.raster_scale, canvas.ink ? 9u : !canvas.ink_layers.empty() ? 8u : direct_high ? 6u : at1::native_ui::high_glyphs(canvas) ? 4u : canvas.glyph_mode ? 2u : std::uint32_t(compact), count, canvas.width, std::uint32_t(canvas.x),
        scene.logical_w, scene.logical_h, scene.x, scene.y, scene.width, scene.height, hw::scene_x_projection(scene.x_scale),
        0,scene.source_x,scene.source_y,std::uint32_t(scene.logical_w!=0)});
    dispatch_linear(kNativeUi, count * g_scale * g_scale, param);
    native_ui_bridge::for_each_write_page_run(target,writes,[&](auto lo,auto hi) {
        const Range r{lo,hi};
        hd_written(r, target.psm);
        mark_rendered(r);
        if (g_source_identity) stamp_pages(r, true);
    });
    return true;
}

bool draw_battle_numbers(const State &state, const at1::battle_numbers::Draw &draw, const char **reason) {
    if (reason) *reason=nullptr;
    const auto refuse=[&](const char *why){if(reason)*reason=why;return false;};
    if (!battle_numbers_bridge::valid(draw)) return refuse("invalid-number-owner");
    if (draw.frame!=frame_count()+1 || draw.epoch!=at1::hud_packets::epoch.load(std::memory_order_acquire))
        return refuse("number-frame-or-epoch");
    if (!battle_numbers_bridge::state(state,draw)) return refuse("number-material-state");
    if (g_image.active || at1::hud_packets::active) return refuse("number-transfer-active");
    const auto tex0=draw.runs[0].tex0;
    const auto psm=unsigned(tex0>>20)&63u;
    const auto image=pages(unsigned(tex0)&16383u,unsigned(tex0>>14)&63u,psm,0,0,255,127);
    const Range palette{((tex0>>37)&16383u)*256,((tex0>>37)&16383u)*256+8192};
    if (image.lo>=image.hi || image.hi>kMemorySize || ((tex0>>61) && palette.hi>kMemorySize))
        return refuse("number-source-wrap");
    // Open batches have not invalidated the source shadow yet. Refuse an
    // overlapping writer before flush_all can materialize it or alter CLUT.
    const auto overlaps=[&](const Range &writes,unsigned format) {
        return (image.overlaps(writes.lo,writes.hi) && (hd_read_mask(psm)&hd_write_mask(format))) ||
            ((tex0>>61) && palette.overlaps(writes.lo,writes.hi));
    };
    if (!g_batch.prims.empty() &&
        (overlaps(pages(g_batch.fbp,g_batch.fbw,g_batch.fpsm,g_batch.minx,g_batch.miny,g_batch.maxx,g_batch.maxy),g_batch.fpsm) ||
         (g_batch.zwrite && overlaps(pages(g_batch.zbp,g_batch.fbw,g_batch.zpsm,g_batch.minx,g_batch.miny,g_batch.maxx,g_batch.maxy),g_batch.zpsm))))
        return refuse("number-source-pending-writer");
    const auto atlas=at1::battle_glyphs::find_atlas(*draw.owner);
    const at1::hd::Request request{tex0,state.texa,0,g_clut_slot,false};
    if (!atlas || !g_battle_probe.matches_indexed_source(request,atlas->indices,atlas->palette))
        return refuse("number-source-content");
    at1::native_ui::Canvas canvas;
    State effective=state;
    effective.ctx[0].alpha=0x44; // first digit run owns it; Burst was checked above
    native_ui_bridge::Target target;
    try {
        if (!compose_battle_numbers(draw,canvas)) return refuse("number-canvas");
        if (!native_ui_bridge::admit(effective,canvas,target,reason)) return false;
    } catch (const std::bad_alloc &) { return refuse("number-allocation"); }
    bool aliases=false;
    native_ui_bridge::for_each_write_page_run(target,native_ui_bridge::write_rect(target,canvas),
        [&](auto lo,auto hi){aliases|=overlaps({lo,hi},target.psm);});
    if (aliases) return refuse("number-source-target-alias");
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

bool draw_authored_rgb24_band(const State &s,const Vertex *v,std::span<const std::uint8_t> rgb,bool owning_cell) {
    // Only a neutral RGB overwrite is supported: neither destination RGB
    // nor depth participates. TEX0/CLD and IMAGE remain under the producer.
    if (!v || !g_device || (g_hd.enabled() && !g_hd.locale_only_palette_tracking()) || s.prim!=0x156 || s.prmodecont!=1 ||
        s.dthe || s.scanmsk || s.texa!=0x8000000080ull) return false;
    const auto &c=s.ctx[0];
    const auto bp=unsigned(c.frame&511u)*32u, bw=unsigned(c.frame>>16&63u);
    const auto psm=unsigned(c.frame>>24&63u);
    const auto tint=[](const Vertex &a) { return unsigned(a.r)|unsigned(a.g)<<8|unsigned(a.b)<<16|unsigned(a.a)<<24; };
    const auto xoff=unsigned(c.xyoffset&65535u), yoff=unsigned(c.xyoffset>>32&65535u);
    if (!bw || psm!=PSMCT24 || (c.test&~0x8000ull)!=0x30000 || !(c.zbuf&(1ull<<32)) || c.fba || (c.frame>>32&0xffffffu) ||
        c.alpha!=0x8000000044ull || tint(v[0])!=0x80808080u || tint(v[1])!=0x80808080u ||
        v[0].x!=xoff || v[0].y!=yoff || v[1].x<=v[0].x || v[1].y<=v[0].y ||
        (((v[1].x-v[0].x)|(v[1].y-v[0].y))&15)) return false;
    const auto w=unsigned(v[1].x-v[0].x)/16, h=unsigned(v[1].y-v[0].y)/16;
    if (w!=bw*64 || h>32 || rgb.size()!=std::size_t(w)*h*3 || v[0].u!=8 || v[0].v!=8 ||
        v[1].u!=w*16+8 || v[1].v!=h*16+8 || c.tex1 || c.clamp) return false;
    const auto target=hw::SceneColorTarget{bp,bw,psm};
    const auto written=pages(bp,bw,psm,0,0,w-1,h-1);
    // Earlier pending uploads and draws must become visible before the new
    // operation. Even if later admission fails the original kick is intact.
    if (!g_ordered_rgb24.band_frontier(target).scene.generation) return false;
    flush_all();
    const auto frontier=g_ordered_rgb24.band_frontier(target);
    const auto &scene=frontier.scene;
    if (!scene.generation || scene.logical_w!=w || scene.logical_h<h ||
        c.scissor!=((w-1ull)<<16 | (scene.logical_h-1ull)<<48) ||
        !hw::scene_color_write_isolated(target,written.lo,written.hi)) return false;
    // This shortcut's integer destination chart can represent only integral
    // aperture edges. Other sample phases use the ordinary native material.
    const double inset = ::at1::camera::project_x(0, scene.width, scene.x_scale);
    const auto left = std::lround(inset);
    if (left < 0 || 2*left >= scene.width || std::abs(inset-left) > 1e-6) return false;
    const auto viewport = scene.width - 2*static_cast<std::uint32_t>(left);
    try {
        auto &painter=g_ordered_rgb24.painter;
        if (!prepare_rgb24_band_pipelines()) return false;
        auto source=painter.prepare_band_source(rgb,w,h);
        if (!source) return false;
        const auto map=g_ordered_rgb24.band_map(target,w,h);
        if (!map) return false;
        auto job=painter.prepare_band_publication(*source,{0x80808080u,0x80000044u,unsigned(c.test),
            unsigned(c.frame>>32),128,false,bool(s.colclamp),bool(s.pabe)},g_vram,map,scene.color,
            {scene.width,scene.height,w,scene.logical_h,0,0,static_cast<std::uint32_t>(left),viewport,owning_cell});
        if (!g_ordered_rgb24.append_band(frontier,std::move(job),written)) return false;
    } catch (const std::bad_alloc &) { return false; }
    hd_written(written,psm);
    mark_rendered(written);
    if (g_source_identity) stamp_pages(written,true);
    return true;
}

namespace {
bool make_window_ui_pipeline() {
    if(g_window_pipeline)return true;
    WGPUShaderSourceWGSL source=WGPU_SHADER_SOURCE_WGSL_INIT;source.code=view(kWindowUiShader);
    WGPUShaderModuleDescriptor md=WGPU_SHADER_MODULE_DESCRIPTOR_INIT;md.nextInChain=&source.chain;
    const auto module=wgpuDeviceCreateShaderModule(g_device,&md);
    if(!module)return false;
    WGPUBindGroupLayoutEntry entries[3]={WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT};
    for(unsigned i=0;i<3;++i) {
        entries[i].binding=i;
        entries[i].visibility=i==2?WGPUShaderStage_Fragment:WGPUShaderStage_Vertex|WGPUShaderStage_Fragment;
        entries[i].buffer.type=i?WGPUBufferBindingType_ReadOnlyStorage:WGPUBufferBindingType_Uniform;
    }
    entries[0].buffer.minBindingSize=16;
    WGPUBindGroupLayoutDescriptor ld=WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;ld.entryCount=3;ld.entries=entries;
    const auto layout=wgpuDeviceCreateBindGroupLayout(g_device,&ld);
    if(!layout){wgpuShaderModuleRelease(module);return false;}
    WGPUPipelineLayoutDescriptor pld=WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;pld.bindGroupLayoutCount=1;pld.bindGroupLayouts=&layout;
    const auto pipeline_layout=wgpuDeviceCreatePipelineLayout(g_device,&pld);
    if(!pipeline_layout){wgpuBindGroupLayoutRelease(layout);wgpuShaderModuleRelease(module);return false;}
    WGPUBlendState blend=WGPU_BLEND_STATE_INIT;
    blend.color.operation=blend.alpha.operation=WGPUBlendOperation_Add;
    blend.color.srcFactor=WGPUBlendFactor_SrcAlpha;blend.color.dstFactor=WGPUBlendFactor_OneMinusSrcAlpha;
    blend.alpha.srcFactor=WGPUBlendFactor_One;blend.alpha.dstFactor=WGPUBlendFactor_OneMinusSrcAlpha;
    WGPUColorTargetState color=WGPU_COLOR_TARGET_STATE_INIT;color.format=g_surface_format;color.blend=&blend;
    WGPUFragmentState fragment=WGPU_FRAGMENT_STATE_INIT;fragment.module=module;fragment.entryPoint=view("fs");fragment.targetCount=1;fragment.targets=&color;
    WGPURenderPipelineDescriptor rd=WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    rd.layout=pipeline_layout;rd.vertex.module=module;rd.vertex.entryPoint=view("vs");rd.fragment=&fragment;
    rd.primitive.topology=WGPUPrimitiveTopology_TriangleList;rd.primitive.cullMode=WGPUCullMode_None;
    g_window_pipeline=wgpuDeviceCreateRenderPipeline(g_device,&rd);
    wgpuPipelineLayoutRelease(pipeline_layout);wgpuShaderModuleRelease(module);
    if(!g_window_pipeline){wgpuBindGroupLayoutRelease(layout);return false;}
    g_window_layout=layout;return true;
}
WindowReceipts encode_window_ui(WGPURenderPassEncoder pass,const WindowPicture &window,
                                at1::window_ui::FittedViewport fitted,bool canonical) {
    WindowReceipts receipts{};
    if((!window.visible_hud() && (!canonical || !window.layers[1])) ||
       !g_window_pipeline || !window_fits_drawable(window.display) ||
       (canonical && !at1::window_ui::same_display(window.display,at1::window_ui::display())))return receipts;
    const auto draw=[&](const WindowLayer &layer,unsigned draws) {
        if (!draws || !layer.gpu || !layer.gpu->group) return false;
        const bool hud=layer.packet.layer==at1::window_ui::Layer::hud;
        const auto instances=hud ? at1::window_ui::hud_fitted_instances(window.display,fitted)
                                 : std::optional<std::uint32_t>{0};
        if(!instances)return false;
        wgpuRenderPassEncoderSetViewport(pass,0,0,float(g_surface_width),float(g_surface_height),0,1);
        if(hud)wgpuRenderPassEncoderSetScissorRect(pass,unsigned(fitted.x),unsigned(fitted.y),
                                                   unsigned(fitted.width),unsigned(fitted.height));
        else wgpuRenderPassEncoderSetScissorRect(pass,0,0,g_surface_width,g_surface_height);
        wgpuRenderPassEncoderSetPipeline(pass,g_window_pipeline);
        wgpuRenderPassEncoderSetBindGroup(pass,0,layer.gpu->group,0,nullptr);
        wgpuRenderPassEncoderDraw(pass,6,draws,0,*instances);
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
            ordered_scene_queue::write_buffer(g_queue,pending->gpu->draws,draw_offset,packet.draws.data()+draws,draw_bytes-draw_offset);
            if(atlas_bytes>atlas_offset)
                packet.atlas.visit(pixels,[&](std::size_t offset,std::span<const std::uint32_t> block){
                    ordered_scene_queue::write_buffer(g_queue,pending->gpu->atlas,offset*sizeof(std::uint32_t),block.data(),block.size_bytes());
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
        const auto buffer=[&](std::size_t bytes,WGPUBufferUsage usage) {
            WGPUBufferDescriptor desc=WGPU_BUFFER_DESCRIPTOR_INIT;desc.size=bytes;desc.usage=usage|WGPUBufferUsage_CopyDst;
            return wgpuDeviceCreateBuffer(g_device,&desc);
        };
        gpu.surface=buffer(16,WGPUBufferUsage_Uniform);
        gpu.draws=buffer(gpu.draw_capacity,WGPUBufferUsage_Storage);
        gpu.atlas=buffer(gpu.atlas_capacity,WGPUBufferUsage_Storage);
        if(!gpu.surface || !gpu.draws || !gpu.atlas)return refuse("window-buffer-allocation");
        WGPUBindGroupEntry entries[3]={WGPU_BIND_GROUP_ENTRY_INIT,WGPU_BIND_GROUP_ENTRY_INIT,WGPU_BIND_GROUP_ENTRY_INIT};
        const WGPUBuffer buffers[]{gpu.surface,gpu.draws,gpu.atlas};
        for(unsigned i=0;i<3;++i){entries[i].binding=i;entries[i].buffer=buffers[i];entries[i].size=WGPU_WHOLE_SIZE;}
        WGPUBindGroupDescriptor desc=WGPU_BIND_GROUP_DESCRIPTOR_INIT;desc.layout=g_window_layout;desc.entryCount=3;desc.entries=entries;
        gpu.group=wgpuDeviceCreateBindGroup(g_device,&desc);
        if(!gpu.group)return refuse("window-group-allocation");
        const float surface[]{float(current.drawable_width),float(current.drawable_height),float(canvas.space.width),float(canvas.space.height)};
        ordered_scene_queue::write_buffer(g_queue,gpu.surface,0,surface,sizeof surface);
        ordered_scene_queue::write_buffer(g_queue,gpu.draws,0,layer->packet.draws.data(),draw_bytes);
        layer->packet.atlas.visit(0,[&](std::size_t offset,std::span<const std::uint32_t> block){
            ordered_scene_queue::write_buffer(g_queue,gpu.atlas,offset*sizeof(std::uint32_t),block.data(),block.size_bytes());
        });
        // A late/dropped source cannot overwrite a retained page. Once sealed
        // a layer is immutable; an encoded async job owns its references.
        layer->gpu=std::move(payload);
        if(!g_window_pictures.stage(std::move(layer)))return refuse("window-source-retired");
        return true;
    } catch(const std::bad_alloc &) {return refuse("window-payload-allocation");}
}

#include "at1_hud_gpu.inc"

namespace native_rt_nearest = ::ps2::gs::compat::rt_nearest;

namespace rt_trace {
// Opt-in evidence only. Bounded window/work/logging; never changes GS state.
struct Window {
    std::uint64_t first{}, last{};
    unsigned scans{}, reports{};
    bool enabled{};
    explicit Window(const char *text) {
        if (!text || !*text) return;
        auto number = [&](std::uint64_t &out) {
            if (*text < '0' || *text > '9') return false;
            while (*text >= '0' && *text <= '9') {
                const unsigned digit = unsigned(*text++ - '0');
                if (out > (UINT64_MAX - digit)/10) return false;
                out = out*10 + digit;
            }
            return true;
        };
        enabled = number(first) && *text++ == ',' && number(last) && !*text &&
            first > 0 && last >= first && last-first < 600;
    }
    bool scan(std::uint64_t frame) {
        if (!enabled || frame < first || frame > last || scans >= 4096 || reports >= 32) return false;
        ++scans; return true;
    }
};
}
// end rt_trace

// Material provenance is a property of the real primitive and its
// effective setup, not whether the canonical tile raster has any samples.
// Call after prior conflicting uploads/draws have been ordered in either route.
static void mark_scene_static_material(const std::uint32_t *setup,std::uint32_t *rec,
                                       int count) {
    if (!g_pc_scene) return;
    const auto flags=setup[0];
    // AF can leave the original texel footprint. Prove the entire stock
    // texture has no rendered subpixels; scene_batch checks final write pages.
    if ((rec[1]&255u)==0 && (flags&(2u|8u|64u|512u|16384u))==(2u|512u|16384u) &&
        ((setup[7]>>8)&2u) && (setup[14]<=2 || setup[14]==0x0au)) {
        const auto source=pages(setup[12],setup[13],setup[14],0,0,
                                (1u<<(setup[15]&255u))-1,(1u<<(setup[15]>>8))-1);
        if (source.lo<source.hi && source.hi<=kMemorySize && !rendered(source)) rec[1]|=hw::kSceneStaticTexture;
    }
    if (count>=2 && scene_static_sprite_texture(setup,rec)) rec[1]|=hw::kSceneStaticSprite;
}

static unsigned scene_battle_caption(const at1::hd::Request &request,
                                     const std::uint32_t *setup,const Vertex *v,int count,
                                     unsigned primitive) {
    return primitive==6 && (setup[0]&(2u|16u))==(2u|16u) && count>=2
        ? battle::caption(request.tex0,v[0].u,v[0].v,v[1].u,v[1].v) : battle::no_caption;
}

// Preserve real source geometry before the fixed GS scissor discards it.
// It shares the existing material resolver and immutable command ordering,
// but never dispatches a GS raster or marks canonical VRAM as written.
static bool draw_native_unclipped(const State &st, std::uint64_t attr, const SetupCache &cache,
                           std::uint32_t (&record)[kPrimWords],const hse::RasterKey *hse_key,
                           const std::uint32_t *s,const Vertex *vertices,int vertex_count) {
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
    if (!clut_batch_reference() && wave_probe()!=WaveProbe::reference && wave_strip_shape(record) &&
        count && b.scene_only.size()+count<kWaveBatchLimit && !cache.mip[0] &&
        !g_pre_has_upload &&
        (!b.scene_only.empty() || wave_batch(b,count,~0u))) {
        const auto si=b.prims[0];
        const auto *base=b.setups.data()+si*kSetupWords;
        if (same_strip_material(s,base) && record[24]<=s[23] &&
            wave_strip_fits(record,wave_strip_axis(record),1u<<(s[15]&255u),1u<<(s[15]>>8))) {
            auto &entry=b.scene_only.emplace_back();
            entry.before=count;
            std::copy_n(record,kPrimWords,entry.shape.begin());
            entry.shape[0]=si;
            entry.shape[2]=0;
            entry.shape[3]=((native_video::kAt1RasterHeight-1u)<<16)|(b.fbw*64u-1u);
            b.across_clut = true;
            ++g_wave_native_only_joined;
            return true;
        }
    }
    emit_all();

    b.fbp=s[1]; b.fbw=s[2]; b.fpsm=s[3]; b.zbp=s[5]; b.zpsm=s[6];
    b.zte=(s[0]&512u)!=0; b.zwrite=b.zte && !(s[0]&32u);
    // Material hazards conservatively cover the source target. These bounds
    // are planner metadata only; native vertex/scissor selection uses raw XY.
    b.minx=b.miny=0; b.maxx=int(b.fbw*64u)-1; b.maxy=native_video::kAt1RasterHeight-1;
    b.setups.assign(s,s+kSetupWords);
    b.mips.assign(cache.mip,cache.mip+kMipWords); b.any_mip=cache.mip[0]!=0;
    if (hd_material_tracking()) {
        const auto request=hd_request(st,attr);
        b.hd.push_back(request);
        if (battle::active)
            b.battle_caption.push_back(scene_battle_caption(request,s,vertices,vertex_count,unsigned(st.prim&7u)));
    }
    mark_scene_static_material(s,record,vertex_count);
    record[0]=0; record[2]=0; record[3]=std::uint32_t(b.maxx)|(std::uint32_t(b.maxy)<<16);
    b.prims.append(record,kPrimWords);

    const auto material=plan_hd(1);
    note_clut_setup(b.setups.data()); // native-only off-scissor draw has no canonical raster
    auto batch=scene_input(b,b.prims.data(),1);
    batch.wide_only=true;
    record_scene_input(b,batch,material);
    reset_batch(); // discard the temporary shape; canonical queue is unchanged
    return true;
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
    auto fringe_proof = q38_neighbour ? std::exchange(g_fringe_at_tag,{}) : std::nullopt;
    const auto *const hse_key=hse::raster_scope?hse::take_raster(&st,v,count):nullptr;
    if (g_image.active && !g_image.pending.empty()) flush_image();
    if (draw_original_hud(st,v,count))return true;
    std::uint64_t attr = st.prim;
    if (!(st.prmodecont & 1u)) attr = (st.prim & 7u) | (st.prmode & ~7ull);
    const std::uint32_t prim = static_cast<std::uint32_t>(st.prim) & 7u;
    const Context &c = st.ctx[(attr >> 9) & 1u];
    SetupCache &cache = g_setup_cache;
    if (cache.generation != g_setup_generation || cache.attr != attr || cache.clut != g_clut_slot
        ) {
        cache.generation = g_setup_generation;
        cache.attr = attr;
        cache.clut = g_clut_slot;
        cache.serial = ++g_setup_serials;
        const std::uint32_t *w = cache.setup;
        cache.flags = make_setup(st, attr, cache.setup);
        cache.key = static_cast<std::uint64_t>(w[1]) | (static_cast<std::uint64_t>(w[2]) << 14) | (static_cast<std::uint64_t>(w[3]) << 20) |
                    (static_cast<std::uint64_t>(w[5]) << 26) | (static_cast<std::uint64_t>(w[6]) << 40);
        cache.mip_top = make_mip(st, attr, cache.mip);
        if (cache.flags & 2u) {
            const std::uint32_t tw = w[15] & 0xFFu, th = w[15] >> 8;
            const int tex_w = std::max(1 << tw, static_cast<int>(w[18] >> 16) + 1), tex_h = std::max(1 << th, static_cast<int>(w[19] >> 16) + 1);
            cache.tex = region(w[12], w[13], w[14], 0, 0, tex_w - 1, tex_h - 1);
            if (cache.mip_top) {  // the other levels are read too: uploads, palette loads and the cuts below must see their memory as well
                const Range levels = mip_range(w, cache.mip, cache.mip_top);
                cache.tex.add(levels.lo, levels.hi);
            }
        }
    }
    const std::uint32_t *setup = cache.setup;
    const std::uint32_t flags = cache.flags;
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
        const bool admitted=draw_native_unclipped(st,attr,cache,rec,hse_key,setup,v,count);
        hse::raster_decline(hse_key,hse::RasterStage::culled);
        return admitted;
    }
    if (stat::g_on) stat::shape(st, attr, v, count, flags, minx, miny, maxx, maxy, cache.tex.lo, cache.tex.hi);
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
    if (b.key != ~0ull && b.key != key) {
        g_why = kWhyKey;
        emit_all();
    }

    if (b.across_clut && (b.zte || zte)) {
        // Different tiles must not see a reordering of aliased FRAME/Z.
        const auto covered = [&](const auto bp, const auto psm) {
            return pages(bp,b.fbw,psm,std::min(b.minx,minx),std::min(b.miny,miny),std::max(b.maxx,maxx),std::max(b.maxy,maxy));
        };
        const auto color=covered(b.fbp,b.fpsm), depth=covered(b.zbp,b.zpsm);
        if (color.hi>kMemorySize || depth.hi>kMemorySize || color.overlaps(depth.lo,depth.hi)) emit_all();
    }

    const Range &tex = cache.tex;
    if (flags & 2u) {
        if (!b.prims.empty()) {
            batch_ranges();
            // A texture made of the upper byte of 32-bit words (PSMT8H, PSMT4HL, PSMT4HH) is not changed by a 24-bit depth buffer: the drawing
            // program writes a PSMZ24 depth value with a 24-bit mask (and/or on the word), so bits 24 to 31 stay as they were. God of War I
            // keeps such a texture in the upper byte of its depth buffer and reads it in hundreds of small draws below deck (docs/gow1.md).
            const std::uint32_t tpsm = setup[14];
            const bool upper_byte = tpsm == PSMT8H || tpsm == PSMT4HL || tpsm == PSMT4HH;
            const bool z_untouched = upper_byte && b.zpsm == PSMZ24;
            // The same holds for a 24-bit colour buffer: write_frame (source_memory.wgsl) keeps bits 24 to 31 of a PSMCT24 word. Gundam vs. Zeta Gundam
            // keeps its font in the upper byte of its 24-bit colour buffer and reads it in thousands of small draws per menu frame (docs/gvz.md).
            const bool fb_untouched = upper_byte && b.fpsm == PSMCT24;
            // A later reader needs the preceding physical VRAM version even
            // when either logical range crosses the end of memory.
            const auto written = [&](const Range &t) { return (!fb_untouched && vram_overlaps(t, b.fb_range)) || (b.zwrite && !z_untouched && vram_overlaps(t, b.z_range)); };
            int rect[4];
            if (written(tex) && cache.mip_top) {
                // The rectangle and word-set tests below know only the base level: a shape that reads other levels too is cut off whenever any level was drawn on.
                g_why = kWhyTexel;
                emit_all();
            } else if (written(tex)) {
                // The tests below are page and box tests. A sprite that reads the memory of the frame in another layout (indices of 8 bits read as the pixels of 32 bits, a
                // texture window with wrap mode 3) is cut off by them although it often touches no word that an earlier shape wrote: exact_clear looks at the words.
                const bool exact_ok = prim == 6 && !shares_frame(setup, b);
                const auto exact_join = [&]() {
                    Range reads;
                    return exact_clear(rec, setup, minx, miny, maxx, maxy, reads) && !(b.zwrite && !z_untouched && vram_overlaps(reads, b.z_range));
                };
                if (!texel_rect(setup, v, count, prim, fst, rect)) {
                    if (!exact_ok || !exact_join()) {
                        g_why = kWhyTexel;
                        emit_all();
                    }
                } else {
                    const Range used = region(setup[12], setup[13], setup[14], rect[0], rect[1], rect[2], rect[3]);
                    const bool small = rect[2] - rect[0] < 64 && rect[3] - rect[1] < 64;
                    const bool cached = b.texflushes == g_texflushes && small && shares_frame(setup, b);
                    const bool same = shares_frame(setup, b);
                    const bool frame = !cached && (same ? drawn_under(b, rect) : vram_overlaps(used, b.fb_range));
                    const bool zhit = b.zwrite && !z_untouched && vram_overlaps(used, b.z_range);
                    if ((frame || zhit) && !(frame && !zhit && exact_ok && exact_join())) {
                        if (g_batch_log_frame > 1 && frame_count() == g_batch_log_frame) {
                            int hit = -1;
                            const std::size_t n = b.prims.size() / kPrimWords;
                            for (std::size_t i = 0; i < n && hit < 0; ++i) {
                                const std::uint32_t lo = b.prims.data()[i * kPrimWords + 2], hi = b.prims.data()[i * kPrimWords + 3];
                                if (rect[0] <= static_cast<int>(hi & 0xFFFFu) && static_cast<int>(lo & 0xFFFFu) <= rect[2] && rect[1] <= static_cast<int>(hi >> 16) && static_cast<int>(lo >> 16) <= rect[3]) hit = static_cast<int>(i);
                            }
                            const std::uint32_t hl = hit >= 0 ? b.prims.data()[hit * kPrimWords + 2] : 0, hh = hit >= 0 ? b.prims.data()[hit * kPrimWords + 3] : 0;
                            std::fprintf(stderr, "[why] prim %d of batch (%zu shapes) type %u: texel rect %d,%d-%d,%d tex bp %u psm %u fb bp %u psm %u same %d cached %d small %d hit shape %d box %u,%u-%u,%u zwrite %d\n", count, n, prim, rect[0], rect[1], rect[2], rect[3],
                                         setup[12], setup[14], setup[1], setup[3], same, cached, small, hit, hl & 0xFFFFu, hl >> 16, hh & 0xFFFFu, hh >> 16, b.zwrite);
                        }
                        g_why = frame ? (same ? kWhyUnder : kWhyOverlap) : kWhyZ;
                        emit_all();
                    }
                }
            }
        }
    }
    if (b.prims.empty()) {
        b.texflushes = g_texflushes;
        b.key = key;
        b.fbp = setup[1];
        b.fbw = setup[2];
        b.fpsm = setup[3];
        b.zbp = setup[5];
        b.zpsm = setup[6];
        b.zte = false;
        b.zwrite = false;
        b.rx1 = -2;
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
    const auto caption = track_battle ? scene_battle_caption(request,setup,v,count,prim) : battle::no_caption;
    const bool same_caption = !track_battle || (!b.battle_caption.empty() && b.battle_caption.back()==caption);
    std::uint32_t setup_index;
    if (setups && b.setup_serial == cache.serial && same_caption) {
        // the setup words did not change since the shape that wrote the last entry (the cache is only rebuilt in the block at the top)
        setup_index = static_cast<std::uint32_t>(setups - 1);
    } else {
        if (setups && std::memcmp(b.setups.data() + (setups - 1) * kSetupWords, setup, kSetupWords * 4) == 0 &&
            std::memcmp(b.mips.data() + (setups - 1) * kMipWords, cache.mip, kMipWords * 4) == 0 &&
            same_caption && (!track_texture || (!b.hd.empty() && hd_same(b.hd.back(), request)))) {
            setup_index = static_cast<std::uint32_t>(setups - 1);
        } else {
            setup_index = static_cast<std::uint32_t>(setups);
            b.setups.insert(b.setups.end(), setup, setup + kSetupWords);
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
    if (flags & 2u) {
        if (g_batch_reads.empty() || g_batch_reads.back().lo != tex.lo || g_batch_reads.back().hi != tex.hi) {
            bool known = false;
            for (const Range &t : g_batch_reads) known = known || (t.lo <= tex.lo && tex.hi <= t.hi);
            if (!known) g_batch_reads.push_back(tex);
        }
    }
    // Upscaled, a bilinear texture the GS drew itself (a copy of the picture for an effect) holds SCALE x SCALE samples per texel: the
    // shader then filters between those samples instead of between whole texels (kUpscaledSource, sample_upscaled in source_memory.wgsl). Only
    // the texels this shape reads count: a big texture may reach round to the frame buffer without reading it.
    static rt_trace::Window rt_window(std::getenv("PS2_GPU_RT_TRACE"));
    // This is deliberately not a general nearest-texture replacement. The
    // experimental sprite must reuse the original tracked read footprint.
    const bool exact_candidate = g_mode==Mode::primary &&
        !g_hd.enabled() &&
        prim==6 && count==2 && fst && g_scale>1 && (flags&2u) && !(flags&16384u) &&
        cache.mip[0]==0 && (setup[15]&255u)<=11 && (setup[15]>>8)<=11 && setup[14]==PSMCT32 && setup[3]==PSMCT32 && !(setup[12]&31u);
    const bool nearest_probe = g_scale > 1 && (flags & 2u) && !(flags & 16384u) &&
        rt_window.scan(frame_count());
    const bool native_rendered = g_scale == 1 && g_pc_scene && prim == 6 && count == 2 && fst &&
        (flags & 16384u) && setup[3] <= PSMCT24 && (setup[14] <= PSMCT16 || setup[14] == PSMCT16S);
    if (!g_title_backdrop.batch && (flags & 2u) &&
        ((g_scale > 1 && ((flags & 16384u) || nearest_probe || exact_candidate)) || native_rendered)) {
        int rect[4];
        if (texel_rect(setup, v, count, prim, fst, rect)) {
            const Range used = region(setup[12], setup[13], setup[14], rect[0], rect[1], rect[2], rect[3]);
            const bool drawn = rendered(pages(setup[12], setup[13], setup[14], rect[0], rect[1], rect[2], rect[3]));
            const bool pending = !b.prims.empty() && vram_overlaps(used, b.fb_range);
            if(exact_candidate && drawn && !pending && used.hi<=kMemorySize &&
                !vram_overlaps(used,b.fb_range)) {
                const auto source_pages=pages(setup[12],setup[13],setup[14],rect[0],rect[1],rect[2],rect[3]);
                bool owned=source_pages.lo<source_pages.hi && source_pages.hi<=kMemorySize;
                for(auto at=source_pages.lo;owned && at<source_pages.hi;at+=8192) owned=g_rendered[at>>13];
                native_rt_nearest::Axis ax,ay;
                if(owned && native_rt_nearest::axis(int(v[0].x)-ofx,int(v[1].x)-ofx,v[0].u,v[1].u,minx,maxx,g_scale,ax) &&
                    native_rt_nearest::axis(int(v[0].y)-ofy,int(v[1].y)-ofy,v[0].v,v[1].v,miny,maxy,g_scale,ay) &&
                    native_rt_nearest::source_inside(ax,maxx-minx,g_scale,1u<<(setup[15]&255u),rect[0],rect[2]) &&
                    native_rt_nearest::source_inside(ay,maxy-miny,g_scale,1u<<(setup[15]>>8),rect[1],rect[3])) {
                    rec[8]=std::uint32_t(ax.base);rec[9]=std::uint32_t(ax.pixel);rec[10]=std::uint32_t(ax.sample);rec[14]=std::uint32_t(ax.denominator);
                    rec[21]=std::uint32_t(ay.base);rec[22]=std::uint32_t(ay.pixel);rec[23]=std::uint32_t(ay.sample);rec[25]=std::uint32_t(ay.denominator);
                    rec[1]|=kExactRtNearest;
                }
            }
            if (drawn || pending) {
                if (flags & 16384u) rec[1] |= native_rendered ? hw::kSceneRenderedTexture : kUpscaledSource;
                if (nearest_probe) {
                    ++rt_window.reports;
                    std::fprintf(stderr, "[rt-nearest-candidate] frame=%llu scale=%u primitive=%u fst=%u flags=%08x source=%u/%u/%u target=%u/%u/%u texrect=%d,%d,%d,%d box=%d,%d,%d,%d drawn=%d pending=%d mip=%08x scan=%u report=%u",
                        static_cast<unsigned long long>(frame_count()), g_scale, prim, unsigned(fst), flags,
                        setup[12], setup[13], setup[14], setup[1], setup[2], setup[3],
                        rect[0], rect[1], rect[2], rect[3], minx, miny, maxx, maxy,
                        int(drawn), int(pending), cache.mip[0], rt_window.scans, rt_window.reports);
                    for (int i=0; i<std::min(count,3); ++i)
                        std::fprintf(stderr, " v%d=%u,%u,%u uv=%u,%u stq=%a,%a,%a", i,
                            v[i].x,v[i].y,v[i].z,v[i].u,v[i].v,double(v[i].s),double(v[i].t),double(v[i].q));
                    std::fprintf(stderr, "\n");
                }
            }
        }
    }
    mark_scene_static_material(setup,rec,count);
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
    if (g_exact.pending_valid || g_exact.state == 1) exact_follow(rec, setup);  // it does nothing else (most shapes: a call saved)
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
    // Retain the existing source-memory/material boundary, but never feed
    // world vertices into its projected-primitive or GIF planners.
    if (g_image.active && !g_image.pending.empty()) flush_image();
    emit_all();
    hw::SceneWorldDraw draw;
    draw.object=source;
    const std::uint64_t attr=source.prim;
    const auto &material=state.ctx[(attr>>9)&1u];
    make_setup(state,attr,draw.setup.data(),&material);
    make_mip(state,attr,draw.mipmaps.data(),&material);
    draw.xy_offset={std::uint32_t(material.xyoffset)&65535u,
                    std::uint32_t(material.xyoffset>>32)&65535u};
    note_clut_setup(draw.setup.data());
    const auto flags=draw.setup[0];
    if ((source.geometry->topology==scene_source::WorldTopology::triangles ||
         source.geometry->topology==scene_source::WorldTopology::strip ||
         source.geometry->topology==scene_source::WorldTopology::fan) &&
        (flags&(2u|8u|64u|512u|16384u))==(2u|512u|16384u) &&
        ((draw.setup[7]>>8)&2u) && (draw.setup[14]<=2 || draw.setup[14]==0x0au)) {
        const auto texture=pages(draw.setup[12],draw.setup[13],draw.setup[14],0,0,
            (1u<<(draw.setup[15]&255u))-1,(1u<<(draw.setup[15]>>8))-1);
        draw.static_texture=texture.lo<texture.hi && texture.hi<=kMemorySize && !rendered(texture);
    }
    if ((attr&16u) && g_hd.enabled()) try {
        hd_bind_sources();
        const at1::hd::Request request{material.tex0,state.texa,material.clamp,g_clut_slot,
            ((material.tex1>>2)&7u)!=0 && ((material.tex1>>6)&7u)>=2};
        const auto region=replacement::source_region(request.tex0,request.clamp);
        const auto width=region.width?region.width:1u<<((request.tex0>>26)&15u);
        const auto height=region.height?region.height:1u<<((request.tex0>>30)&15u);
        const auto &w=draw.setup;
        const auto texture=pages(w[12],w[13],w[14],int(region.x),int(region.y),
            int(region.x+width-1),int(region.y+height-1));
        const auto color=pages(w[1],w[2],w[3],int(w[10]&65535u),int(w[11]&65535u),
            int(w[10]>>16),int(w[11]>>16));
        const auto depth=pages(w[5],w[2],w[6],int(w[10]&65535u),int(w[11]&65535u),
            int(w[10]>>16),int(w[11]>>16));
        const auto invalid=[](const Range &r){return r.lo>=r.hi || r.hi>kMemorySize;};
        const bool writes_depth=(w[0]&(512u|32u))==512u;
        const auto read_mask=hd_read_mask(w[14]);
        const bool feedback=invalid(texture) || invalid(color) || (writes_depth && invalid(depth)) ||
            (texture.overlaps(color.lo,color.hi) && (read_mask&hd_write_mask(w[3]))) ||
            (writes_depth && texture.overlaps(depth.lo,depth.hi) && (read_mask&hd_write_mask(w[6])));
        if (feedback) g_hd.refuse();
        else if (auto image=g_hd.lookup(request)) {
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
    // Native world geometry owns these writes even though it never creates a
    // packed vertex batch. Keep texture/HD provenance in the same source
    // order; conservative scissor bounds require no CPU vertex projection.
    const auto &w=draw.setup;
    const auto written=[&](unsigned bp,unsigned psm) {
        const auto range=pages(bp,w[2],psm,int(w[10]&65535u),int(w[11]&65535u),
                               int(w[10]>>16),int(w[11]>>16));
        hd_written(range,psm);
        mark_rendered(range);
        stamp_pages(range,true);
    };
    written(w[1],w[3]);
    if ((w[0]&(512u|32u))==512u) written(w[5],w[6]);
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
    if (g_image.active && !g_image.pending.empty()) flush_image();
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
using SpritePair = std::array<Vertex,2>;

// Source-side adapter: one effective material and an explicit ordered list
// of complete quads. No GIF interpretation, owner IDs, tile expansion or
// later alternate-list replay. The render owner inserts the typed transfer
// and the existing hardware draw at the next canonical command boundary.
void emit_title(const State &s, const Vertex (&v)[2], std::shared_ptr<const at1::hd::Image> image,
                hw::TitleLayer layer = hw::TitleLayer::none, std::uint32_t material = hw::kOwnedRgba) {
    emit_all();
    g_title_backdrop.batch = std::move(image);
    g_title_backdrop.batch_state = &s;
    g_title_backdrop.batch_vertices = v;
    g_title_backdrop.batch_layer = layer;
    g_title_backdrop.batch_material = material;
    ++g_setup_generation;
    draw(s, v, 2);
    emit_all();
    ++g_setup_generation;
    g_title_backdrop.batch.reset();
    g_title_backdrop.batch_state = nullptr;
    g_title_backdrop.batch_vertices = nullptr;
    g_title_backdrop.batch_layer = hw::TitleLayer::none;
    g_title_backdrop.batch_material = hw::kOwnedRgba;
}

FmvPicture certify_fmv_picture(const State &s, const Vertex (&v)[2],
                               const std::shared_ptr<const at1::hd::Image> &image, const char *&stage) {
    // The FMV transaction authenticates every source strip before its decoded
    // frame is submitted. Scanout eligibility also requires a complete overwrite.
    using at1_fmv::width;
    using at1_fmv::height;
    stage="producer/primitive";
    if (!g_pc_scene || !image || image->format != 4 || !(s.prmodecont & 1u) ||
        (s.prim & 0x7ffu) != 0x156u || (s.dthe & 1u) || (s.pabe & 1u) || (s.scanmsk & 3u)) return {};
    const bool doubled = image->width == width/2 && image->height == height/2;
    stage="decoded extent";
    if ((!doubled && (image->width != width || image->height != height)) ||
        image->blocks.size() != std::size_t(image->width)*image->height) return {};
    const auto &c = s.ctx[0];
    const std::uint32_t bp = (c.frame & 511u)*32u, psm = (c.frame>>24) & 63u;
    const bool linear = (c.tex1 & 0x1fcu) == 0x60u;
    stage="effective material";
    if (((c.frame>>16)&63u) != width/64 || psm > PSMCT24 || (c.frame>>32) ||
        (c.test & 0x4001u) || ((c.test & 0x10000u) && ((c.test>>17)&3u) != 1u) ||
        (c.alpha & 255u) != 0x44 || (c.clamp & 0xau) || ((c.tex0>>20)&63u) != PSMCT32 ||
        ((c.tex0>>35)&3u) || (linear ? doubled : (c.tex1 & 0x1fcu) != 0)) return {};
    stage="full clip";
    if ((c.scissor & 0x07ff07ff07ff07ffull) != ((std::uint64_t(width-1)<<16)|(std::uint64_t(height-1)<<48)) ||
        v[0].x != (c.xyoffset & 65535u) || v[0].y != ((c.xyoffset>>32)&65535u) ||
        v[1].x != v[0].x+width*16 || v[1].y != v[0].y+height*16) return {};
    const auto phase = doubled ? 4u : 8u;
    stage="authored UV/tint";
    if (v[0].u != phase || v[0].v != phase || v[1].u != image->width*16+phase || v[1].v != image->height*16+phase ||
        std::any_of(std::begin(v), std::end(v), [](const Vertex &p) { return p.r!=128 || p.g!=128 || p.b!=128 || p.a!=128; })) return {};
    stage="decoded alpha not opaque";
    if (((c.tex0>>34)&1u) && std::any_of(image->blocks.begin(),image->blocks.end(),
                                      [](std::uint32_t p) { return (p>>24)!=128; })) return {};
    const auto color=pages(bp,width/64,psm,0,0,width-1,height-1);
    stage="unaliased color extent";
    if (color.hi>kMemorySize) return {};
    stage="certified";
    return {image,color,bp,psm,linear};
}

struct FmvPainter {
    WGPUDevice device = nullptr;
    WGPUComputePipeline pipeline = nullptr;
    WGPUBindGroupLayout layout = nullptr;
    WGPUBuffer source = nullptr;
    std::shared_ptr<const at1::hd::Image> uploaded;
    ~FmvPainter() { clear(); }
    void clear() {
        g_fmv_raster = {};
        if (source) wgpuBufferRelease(source);
        if (layout) wgpuBindGroupLayoutRelease(layout);
        if (pipeline) wgpuComputePipelineRelease(pipeline);
        source = nullptr; layout = nullptr; pipeline = nullptr; uploaded.reset();
    }
    bool ready() {
        if (device == g_device) return source != nullptr;
        clear();
        device = g_device;
        // Source is decoded CT32, not either GS bank. Remove exactly the
        // half-destination-pixel UV bias certified above and sample at the
        // native target centres, clamping to the immutable decoded extent.
        static constexpr char shader[] = R"WGSL(
@group(0) @binding(0) var<storage,read> src: array<u32>;
@group(0) @binding(1) var<storage,read_write> dst: array<u32>;
fn texel(p: vec2<i32>, size: vec2<u32>) -> vec4<f32> {
    let xy = vec2<u32>(clamp(p,vec2<i32>(0),vec2<i32>(size)-1));
    return unpack4x8unorm(src[8u+xy.y*size.x+xy.x]);
}
@compute @workgroup_size(8,8)
fn movie(@builtin(global_invocation_id) id: vec3<u32>) {
    let extent=vec2(src[0],src[1]);
    if (any(id.xy>=extent)) { return; }
    let size=vec2(src[3],src[4]);
    let at=id.y*src[2]+id.x;
    if (src[5]==0u) {
        let xy=((id.xy*2u+1u)*size)/(2u*extent);
        dst[at]=src[8u+xy.y*size.x+xy.x]|0xff000000u;
    } else {
        let q=(vec2<f32>(id.xy)+0.5)*vec2<f32>(size)/vec2<f32>(extent)-0.5;
        let p=vec2<i32>(floor(q)); let f=fract(q);
        let a=mix(texel(p,size),texel(p+vec2(1,0),size),f.x);
        let b=mix(texel(p+vec2(0,1),size),texel(p+vec2(1,1),size),f.x);
        dst[at]=pack4x8unorm(vec4(mix(a,b,f.y).rgb,1.0));
    }
})WGSL";
        ShaderStartupScopes errors;
        auto text=WGPU_SHADER_SOURCE_WGSL_INIT;
        text.code=view(shader);
        auto md=WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
        md.nextInChain=&text.chain;
        auto module=wgpuDeviceCreateShaderModule(device,&md);
        if (module) {
            auto pd=WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
            pd.compute.module=module; pd.compute.entryPoint=view("movie");
            pipeline=wgpuDeviceCreateComputePipeline(device,&pd);
            wgpuShaderModuleRelease(module);
            if (pipeline) layout=wgpuComputePipelineGetBindGroupLayout(pipeline,0);
            if (layout) source=make_buffer((8u+at1_fmv::width*at1_fmv::height)*4u,WGPUBufferUsage_Storage|WGPUBufferUsage_CopyDst);
        }
        if (!errors.finish()) clear();
        return source != nullptr;
    }
} g_fmv_painter;

bool queue_fmv_seal(const FmvPicture &picture, native_video::SceneExtent size, std::uint32_t pitch) {
    if (!g_fmv_painter.ready()) return false;
    auto &painter=g_fmv_painter;
    const auto &image=picture.image;
    FmvRaster raster{image,g_scene_pixels,size.width,size.height,pitch,picture.linear};
    // The output is already ordered on the same queue. Another token can
    // present it without rewriting its source or re-recording the scaling pass.
    if (!g_fmv_seal.group && raster == g_fmv_raster) return true;
    WGPUBindGroupEntry entries[]{WGPU_BIND_GROUP_ENTRY_INIT,WGPU_BIND_GROUP_ENTRY_INIT};
    entries[0].buffer=painter.source;
    entries[1].binding=1; entries[1].buffer=g_scene_pixels;
    auto bd=WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    bd.layout=painter.layout; bd.entryCount=std::size(entries); bd.entries=entries;
    auto group=wgpuDeviceCreateBindGroup(g_device,&bd);
    if (!group) return false;
    const std::uint32_t info[8]{size.width,size.height,pitch,image->width,image->height,picture.linear};
    post::drain(); // previous submitted source owns both buffers until queued
    ordered_scene_queue::write_buffer(g_queue,painter.source,0,info,sizeof info);
    if (painter.uploaded != image) {
        ordered_scene_queue::write_buffer(g_queue,painter.source,sizeof info,image->blocks.data(),image->blocks.size()*4);
        painter.uploaded=image;
    }
    g_fmv_seal={group,std::move(raster)};
    return true;
}

void fmv_scene_encode(WGPUCommandEncoder enc) {
    auto seal=std::exchange(g_fmv_seal,{});
    auto pass=wgpuCommandEncoderBeginComputePass(enc,nullptr);
    wgpuComputePassEncoderSetPipeline(pass,g_fmv_painter.pipeline);
    wgpuComputePassEncoderSetBindGroup(pass,0,seal.group,0,nullptr);
    wgpuComputePassEncoderDispatchWorkgroups(pass,(seal.raster.width+7)/8,(seal.raster.height+7)/8,1);
    wgpuComputePassEncoderEnd(pass);
    wgpuComputePassEncoderRelease(pass);
    wgpuBindGroupRelease(seal.group);
    g_fmv_raster = std::move(seal.raster);
}
}

bool can_draw_fmv() {
    return g_mode == Mode::primary && g_device &&
        !g_title_backdrop.count && !g_title_backdrop.batch && !g_image.active;
}

void draw_fmv(const State &s, const Vertex (&v)[2], std::shared_ptr<const ::at1::hd::Image> image) {
    emit_title(s,v,image,hw::TitleLayer::none,hw::kOwnedFmvRgba);
    const auto &c=s.ctx[0];
    const auto bp=(c.frame&511u)*32u;
    if(auto *bank=fmv_bank(bp);bank && g_pc_scene) {
        const char *stage=nullptr;
        *bank=certify_fmv_picture(s,v,image,stage);
        if(bank->image && g_raster_seal.wide)bank->after_wide_seal=g_raster_seal.frame;
    }
    g_fmv_native_draws.fetch_add(1,std::memory_order_relaxed);
}

bool prepare_title(const State &s, const at1_title_backdrop::Plan &plan) {
    auto &title = g_title_backdrop;
    if (g_mode != Mode::primary || !g_device || title.count || g_image.active ||
        (plan.draw_only && (g_hd.enabled() || plan.direct || plan.count != 1)) ||
        !plan.count || plan.count > 2 || plan.x > 65535u - 640u*16 || plan.y > 65535u - 448u*16 ||
        (!plan.direct && ((s.ctx[0].clamp & 0xau) || ((s.ctx[0].tex1 >> 2) & 7u)))) return false;
    std::array<std::shared_ptr<const at1::hd::Image>, 2> images;
    try {
        for (unsigned i = 0; i < plan.count; ++i) {
            images[i] = title.image(plan.layers[i].rgb, plan.draw_only);
            if (!images[i]) return false;
        }
    } catch (const std::bad_alloc &) { return false; }
    if (plan.direct) {
        if (plan.count != 1 || (plan.frame_page != 0 && plan.frame_page != 140)) return false;
        State copy{};
        copy.prmodecont = copy.colclamp = 1;
        copy.prim = 0x116; // sprite, TME, FST, no ABE or fog
        auto &c = copy.ctx[0];
        c.frame = plan.frame_page | (10ull << 16) | (1ull << 24);
        c.scissor = (639ull << 16) | (447ull << 48);
        c.tex0 = (10ull << 14) | (1ull << 20) | (10ull << 26) | (9ull << 30) | (1ull << 35); // CT24 DECAL/RGB
        Vertex vertices[2]{};
        vertices[0].a = vertices[1].a = 128;
        vertices[1].u = vertices[1].x = 640u*16;
        vertices[1].v = vertices[1].y = 448u*16;
        emit_title(copy, vertices, std::move(images[0]), hw::TitleLayer::whole);
        title.direct.fetch_add(1,std::memory_order_relaxed);
        return true;
    }
    title.images = std::move(images);
    title.x = plan.x; title.y = plan.y; title.tex0 = plan.tex0;
    for (unsigned i = 0; i < plan.count; ++i) title.rgba[i] = plan.layers[i].rgba;
    title.cursor = 0;
    title.count = plan.count;
    title.title_lease = !plan.draw_only;
    title_pending = true;
    if (!plan.draw_only) (plan.count == 1 ? title.one : title.two).fetch_add(1,std::memory_order_relaxed);
    return true;
}

void reset_title() {
    auto &title = g_title_backdrop;
    title.cursor = title.count = 0;
    title.title_lease = false;
    title.images = {};
    title_pending = false;
}

void consume_title_sprite(const State &s, const Vertex *v) {
    auto &title = g_title_backdrop;
    // Use the actual packet state for TEST, ALPHA, TEXA, FRAME, XYOFFSET,
    // SCISSOR and TEX1; only the image extent/UV endpoints change.
    State whole = s;
    whole.ctx[0].tex0 = (s.ctx[0].tex0 & ~(15ull << 30)) | (9ull << 30);
    Vertex expanded[] = {v[0], v[1]};
    expanded[1].y += (at1_title_backdrop::height - 32) * 16;
    expanded[1].v += (at1_title_backdrop::height - 32) * 16;
    const auto layer = !title.title_lease ? hw::TitleLayer::none : title.count == 1 ? hw::TitleLayer::whole :
        title.cursor == 0 ? hw::TitleLayer::begin : hw::TitleLayer::end;
    emit_title(whole, expanded, title.images[title.cursor++], layer);
    if (title.cursor == title.count) reset_title();
}

bool draw_title_sprite(const State &s, const Vertex *v, int count) {
    auto &title = g_title_backdrop;
    if (!title.count || count != 2 || (s.prim & 0x7ffu) != 0x156u || !(s.prmodecont & 1u) || s.ctx[0].tex0 != title.tex0) return false;
    const auto color = [](const Vertex &a) { return a.r | (std::uint32_t(a.g) << 8) | (std::uint32_t(a.b) << 16) | (std::uint32_t(a.a) << 24); };
    if (v[0].x != title.x || v[1].x != title.x + 640u*16 || v[0].y != title.y || v[1].y != title.y + 32u*16 ||
        v[0].u != 8 || v[1].u != 640u*16 + 8 || v[0].v != 8 || v[1].v != 32u*16 + 8 ||
        color(v[0]) != title.rgba[title.cursor] || color(v[1]) != title.rgba[title.cursor]) return false;
    consume_title_sprite(s, v);
    return true;
}

void image_begin(const State &s) {
    flush_image();
    Image &im = g_image;
    const std::uint64_t buf = s.bitbltbuf, pos = s.trxpos, reg = s.trxreg;
    im = Image{};
    im.dbp = static_cast<std::uint32_t>(buf >> 32) & 0x3FFFu;
    im.dbw = static_cast<std::uint32_t>(buf >> 48) & 0x3Fu;
    im.dpsm = static_cast<std::uint32_t>(buf >> 56) & 0x3Fu;
    im.dsax = static_cast<std::uint32_t>(pos >> 32) & 0x7FFu;
    im.dsay = static_cast<std::uint32_t>(pos >> 48) & 0x7FFu;
    im.rrw = static_cast<std::uint32_t>(reg) & 0xFFFu;
    im.total = im.rrw * (static_cast<std::uint32_t>(reg >> 32) & 0xFFFu);
    im.bpp = bits_per_pixel(im.dpsm);
    im.id = ++g_image_ids ? g_image_ids : ++g_image_ids;
    im.active = im.total != 0;
    if (stat::g_on && im.active) stat::upload(im.dbp, im.dbw, im.dpsm, static_cast<int>(im.dsax), static_cast<int>(im.dsay), im.rrw, im.total / im.rrw, static_cast<std::uint64_t>(im.total) * im.bpp / 8);
}

void image_data(const std::uint8_t *data, std::size_t bytes) {
    Image &im = g_image;
    if (!im.active) return;
    if (im.pending.empty() && !im.lead_bits) {
        const std::uint64_t used = queue_upload(data, bytes, 0);
        const std::size_t whole = static_cast<std::size_t>(used / 8);
        if (im.done < im.total && whole < bytes) im.pending.assign(data + whole, data + bytes);
        im.lead_bits = static_cast<std::uint32_t>(used % 8);
        finish_image_if_done();
        return;
    }
    im.pending.insert(im.pending.end(), data, data + bytes);
}

void image_data_resident(const std::uint8_t *data, std::size_t bytes) {
    const Image &im = g_image;
    if (!im.active || im.dpsm != PSMCT24 || im.done || im.lead_bits || !im.pending.empty() ||
        bytes != std::uint64_t(im.total) * 3) {
        image_data(data, bytes);
        return;
    }
    // Reuse source bytes across destination banks/fades; the GPU still writes
    // RGB to the current bank and preserves its alpha. A pinned/full cache
    // falls back to the ordinary arena instead of forcing another submit.
    queue_upload(data, bytes, 0, true);
    finish_image_if_done();
}

void local_copy(const State &s) {
    g_why = kWhyCopy;
    flush_all();
    g_why = kWhyFlush;
    const std::uint64_t buf = s.bitbltbuf, pos = s.trxpos, reg = s.trxreg;
    const std::uint32_t w = static_cast<std::uint32_t>(reg) & 0xFFFu, h = static_cast<std::uint32_t>(reg >> 32) & 0xFFFu;
    if (!w || !h) return;
    const auto dbp = std::uint32_t(buf >> 32) & 0x3FFFu, dbw = std::uint32_t(buf >> 48) & 0x3Fu,
               dpsm = std::uint32_t(buf >> 56) & 0x3Fu;
    const auto dx = std::uint32_t(pos >> 32) & 0x7FFu, dy = std::uint32_t(pos >> 48) & 0x7FFu;
    if (stat::g_on) stat::local_copy(dbp, dbw, dpsm, dx, dy, w, h);
    const auto destination = [&](auto visit) { for_each_copy_write_range(dbp, dbw, dpsm, dx, dy, w, h, visit); };
    destination([&](const Range &to) {
        mark_rendered(to);
    });
    if (hd_tracking()) {
        const std::uint32_t from[7] = {std::uint32_t(buf)&16383u,std::uint32_t(buf>>16)&63u,std::uint32_t(buf>>24)&63u,
                                      std::uint32_t(pos)&2047u,std::uint32_t(pos>>16)&2047u,w,h};
        const std::uint32_t to[8] = {std::uint32_t(buf>>32)&16383u,std::uint32_t(buf>>48)&63u,std::uint32_t(buf>>56)&63u,
                                    std::uint32_t(pos>>32)&2047u,std::uint32_t(pos>>48)&2047u,w,h,std::uint32_t(pos>>59)&3u};
        std::uint32_t pw, ph;
        page_size(dpsm,pw,ph);
        const auto pitch = std::max(1u,dbw*64/pw)*pw;
        const auto bytes = pages(dbp,dbw,dpsm,dx,dy,dx+w-1,dy+h-1);
        // Copy dispatches are ordered, but duplicate destinations are not,
        // and a copy clipped by scratch has no full CPU witness. Both shadow
        // owners must refuse it independently of the chosen scene route.
        const auto pixels = std::uint64_t(w)*h;
        if (dx+w > std::min(2048u,pitch) || dy+h > 2048u || bytes.hi > kMemorySize ||
            pixels > (2u<<20) || pixels*g_scale*g_scale > std::uint64_t(g_copy_words)+2ull*g_field_words) {
            destination([&](const Range &r) {
                const auto mask=fringe_transfer_mask(dpsm);
                g_hd.invalidate(r.lo,r.hi,mask);
                g_battle_probe.invalidate(r.lo,r.hi,mask);
            });
        } else {
            g_hd.local_copy(from,to);
            g_battle_probe.local_copy(from,to);
        }
    }
    if (g_source_identity) destination([](const Range &to) { stamp_pages(to, true); });
    const std::uint32_t read = push_params({static_cast<std::uint32_t>(buf) & 0x3FFFu, static_cast<std::uint32_t>(buf >> 16) & 0x3Fu, static_cast<std::uint32_t>(buf >> 24) & 0x3Fu,
                                            static_cast<std::uint32_t>(pos) & 0x7FFu, static_cast<std::uint32_t>(pos >> 16) & 0x7FFu, w, h});
    const std::uint32_t write = push_params({static_cast<std::uint32_t>(buf >> 32) & 0x3FFFu, static_cast<std::uint32_t>(buf >> 48) & 0x3Fu, static_cast<std::uint32_t>(buf >> 56) & 0x3Fu,
                                             static_cast<std::uint32_t>(pos >> 32) & 0x7FFu, static_cast<std::uint32_t>(pos >> 48) & 0x7FFu, w, h,
                                             static_cast<std::uint32_t>(pos >> 59) & 3u});
    dispatch_linear(kCopyRead, w * h * g_scale * g_scale, read);
    dispatch_linear(kCopyWrite, w * h * g_scale * g_scale, write);
    if (g_pc_scene) {
        // Native imports observe the completed copy, including exact wrapped
        // destination cells, before the next native draw at this frontier.
        const std::uint32_t upload[11]{dbp,dbw,dpsm,dx,dy,w,0,w*h,0,0,0};
        hw::scene_position(static_cast<std::uint32_t>(g_commands.size()));
        hw::scene_begin_uploads();
        hw::scene_writer(0,kMemorySize,dpsm,upload);
        hw::scene_end_uploads();
    }
}

static void fringe_before_neighbour_clut(const q38_source::Receipt &source, std::uint64_t upper) {
    g_fringe_at_tag.reset();
    const auto tex0 = source.tex0;
    if (!g_pc_scene || g_mode != Mode::primary ||
        !q38_source::current(source) || upper != q38_source::word<std::uint64_t>(source.packet.data()+32) ||
        (upper >> 61) != 1 || (tex0 >> 51) != (1u << 10)) return;
    const auto tw = unsigned(tex0 >> 26)&15u, th = unsigned(tex0 >> 30)&15u;
    if (tw > 10 || th > 10) return;
    const auto taps = [](unsigned a, unsigned b, unsigned size) {
        // Convex interpolation of FST endpoints. Include both bilinear
        // taps plus rounding at integer endpoints, then ordinary CLAMP.
        const auto lo = std::clamp(int(std::min(a,b)/16)-1,0,int(size)-1);
        const auto hi = std::clamp(int(std::max(a,b)/16)+1,0,int(size)-1);
        return std::pair{unsigned(lo),unsigned(hi)};
    };
    const auto &a = source.lower[0], &b = source.lower[1];
    if (a.x >= b.x || a.y >= b.y || b.x > 65535 || b.y > 65535 || a.z > 0xffffff || b.z > 0xffffff ||
        std::max({a.u,a.v,b.u,b.v}) > 0x3fff ||
        std::ranges::any_of(source.pack_rgba,[](unsigned c) { return c>255; })) return;
    const auto [x0,x1] = taps(a.u,b.u,1u<<tw);
    const auto [y0,y1] = taps(a.v,b.v,1u<<th);
    const at1::hd::TextureRect rect{x0,y0,x1-x0+1,y1-y0+1};
    const auto indices = pages(unsigned(tex0)&0x3fff, unsigned(tex0>>14)&63u, PSMT4HL, x0,y0,x1,y1);
    const auto palette = pages(unsigned(tex0>>37)&0x3fff, 1, PSMCT32, 0,0,7,1);
    if (indices.hi > kMemorySize || palette.hi > kMemorySize) return; // no source wrap/alias
    auto shadow = g_hd.observe_fringe_shadow(tex0,rect);
    if (!shadow || shadow->alpha_max() > 128) return;
    const auto position = hw::scene_fringe_position({source.epoch,shadow->stamp(),tex0,0,shadow->alpha_max(),true},
                                                   fringe_prefix_setup(g_batch));
    const auto prefix = g_batch.prims.size()/kPrimWords;
    FringeProof proof{source.epoch,source.invocation,g_serial,g_commands.size(),prefix,rect,indices,palette,*shadow,position};
    if (position.lifetime && fringe_pending_clear(proof) && fringe_prefix_clear(proof,g_batch,prefix))
        g_fringe_at_tag = std::move(proof);
}

void load_clut(std::uint64_t tex0, std::uint64_t texclut) {
    // Exact scope: PRE only sets PRIM/Q, then PACKED RGBAQ, TEX0_1,
    // UV/XYZF2, UV/XYZF2 (one kick). This is the first GPU side effect,
    // before the original CLD can flush pending IMAGE or cut the batch.
    if (const auto *source = q38_source::next_kick) fringe_before_neighbour_clut(*source,tex0);
    const GifWork::Scope sample(GifWork::clut);
    const bool observe = observe_locale_clut();
    const bool locale_reuse = !observe && !clut_batch_reference() && g_hd.locale_only_palette_tracking();
    const bool pending_image = observe && g_image.active;
    flush_image();
    const std::uint32_t psm = static_cast<std::uint32_t>(tex0 >> 20) & 0x3Fu;
    const std::uint32_t cpsm = (static_cast<std::uint32_t>(tex0 >> 51) & 0xFu) == 0 ? PSMCT32 : static_cast<std::uint32_t>(tex0 >> 51) & 0xFu;
    const std::uint32_t next = (g_clut_cursor + 1) % kClutSlots;
    const std::uint32_t tc = static_cast<std::uint32_t>(texclut);
    const std::uint32_t cbp = static_cast<std::uint32_t>(tex0 >> 37) & 0x3FFFu, csm = static_cast<std::uint32_t>(tex0 >> 55) & 1u;
    const std::uint32_t cbw = tc & 0x3Fu, cou = (tc >> 6) & 0x3Fu, cov = (tc >> 12) & 0x3FFu;
    if (stat::g_on) stat::clut_load();
    PreOp op;
    op.clut = true;
    const std::uint32_t rec[10] = {g_clut_slot, next, cbp, cpsm, csm, static_cast<std::uint32_t>(tex0 >> 56) & 0x1Fu, (psm == PSMT8 || psm == PSMT8H) ? 1u : 0u, cbw, cou, cov};
    ++g_clut_requests;
    const auto reuse_current = [] {
        if (!clut_batch_reference() && !g_batch.prims.empty()) g_batch.across_clut = true;
        ++g_clut_reused;
    };
    if (current_clut_reusable(rec)) { reuse_current(); return; }
    // Unlike legacy slot reuse, both mirror-aware paths can publish a new
    // catalogue. At the cap, hand off the old epoch before binding it; a
    // native latch certified for that epoch cannot cross this boundary.
    const bool full_budget = g_clut_loads >= clut_submit_load_limit();
    const auto mirrors_unchanged = [] {
        return g_current_clut.hd == g_hd.palette_observation() &&
               g_current_clut.battle == g_battle_probe.palette_observation();
    };
    if (!full_budget && locale_reuse && !g_current_clut.legacy && current_clut_source_unchanged(rec) && mirrors_unchanged()) {
        // The catalog can be published between palette requests. Bind it just
        // as on the physical load path, then recheck both CPU shadow owners.
        hd_bind_sources();
        if (mirrors_unchanged()) { reuse_current(); return; }
    }
    const bool native_latch = cpsm == PSMCT32 && !csm && rec[6] && !observe &&
                              !clut_batch_reference() && clut_source_trackable(rec);
    if (native_latch && !full_budget) {
        const auto &l = native_clut_latch(cbp);
        // Pending palette records are encoded by one parallel dispatch. A
        // historical parent in its middle would split the chain at the next
        // physical load (including a partial load inheriting either half).
        // Prefer the batched write here; reuse freely across real boundaries.
        if ((g_pre.empty() || !g_pre.back().clut || l.slot == g_clut_slot) &&
            l.cbp == cbp && l.serial == g_serial && l.inheritance == g_clut_inheritance &&
            clut_pages_unchanged(l.source_pages(), l.seq)) {
            hd_bind_sources(); // keep publication/lazy tracking at the original request
            if (l.hd == l.shadow(g_hd) && l.battle == l.shadow(g_battle_probe)) {
                g_clut_slot = l.slot;
                // This slot is now live even if all earlier draws used direct
                // color. Don't let the end-of-submit cover pass remove it.
                g_clut_use[l.slot] = clut_keep;
                g_current_clut.valid = false;
                reuse_current();
                ++g_clut_native_rebound;
                return;
            }
        }
    }
    if (observe && g_clut_observation.serial != g_serial) g_clut_observation = {g_serial, 0};
    op.range = csm ? region(cbp, cbw, cpsm, static_cast<int>(cou * 16), static_cast<int>(cov), static_cast<int>(cou * 16 + 255), static_cast<int>(cov))
                   : region(cbp, 1, cpsm, 0, 0, 15, 15);
    bool candidate = observe && !pending_image && !g_image.active && !g_current_clut.legacy &&
                     current_clut_source_unchanged(rec) && op.range.hi <= kMemorySize;
    // Even a broader queue_pre range must not require a pending draw to flush.
    // Do not use the mutating batch_conflict() for this diagnostic check.
    if (candidate && !g_batch.prims.empty()) {
        const auto &b = g_batch;
        const auto overlaps = [&](auto bp, auto psm) {
            return region(bp, b.fbw, psm, b.minx, b.miny, b.maxx, b.maxy).overlaps(op.range.lo, op.range.hi);
        };
        candidate = !overlaps(b.fbp, b.fpsm) && !(b.zte && overlaps(b.zbp, b.zpsm));
    }
    bool full = false;
    std::uint32_t full_loads = 0;
    double full_ms = 0;
    // Reused requests returned above. Before the next real load, submit the
    // older slot's dependent draws and any staged native scene work in order.
    // The slot itself survives; the triggering load inherits it on the queue.
    if (full_budget) {
        full = true;
        if (auto *work=GifWork::active) ++work->clut_full;
        const bool time_full = observe && GifWork::active;
        full_loads = g_clut_loads;
        const auto start = time_full ? ps2::hitch::Clock::now() : ps2::hitch::Clock::time_point{};
        emit_all();
        submit();
        if (time_full) full_ms = ps2::hitch::ms_since(start);
    }
    std::memcpy(op.rec, rec, sizeof rec);
    {  // word 10: the slot entries the load writes, for load_clut in source_memory.wgsl (clut_entry): the first, and how many from there (wrapping at 512)
        const bool eight = rec[6] != 0;
        const std::uint32_t csa = rec[5], start = csm ? (csa * 16u) & 511u : eight ? 0u : (csa & 15u) * 16u;
        op.rec[10] = start | (eight ? 256u : 16u) << 16;
    }
    queue_pre(op);
    hd_bind_sources();
    // Check after the real bind to catch a newly published source catalog or
    // tracking allocation. A partial load inherits every non-written entry;
    // the two unchanged stamps prove the written values and validity as well.
    const bool would_reuse = candidate && g_current_clut.hd == g_hd.palette_observation() &&
                            g_current_clut.battle == g_battle_probe.palette_observation();
    if (observe) {
        if (!full) g_clut_observation.would_reuse += would_reuse;
        else if (full_ms > ps2::hitch::threshold_ms()) {
            // This request actually allocates in the next epoch. Report its
            // counterfactual separately from the loads that filled this one.
            std::fprintf(stderr, "[hitch-clut] frame=%llu submit_epoch=%llu clut_loads=%u would_reuse=%u trigger_would_reuse=%u full_ms=%.2f\n",
                static_cast<unsigned long long>(frame_count()), static_cast<unsigned long long>(g_clut_observation.serial),
                full_loads, g_clut_observation.would_reuse, unsigned(would_reuse), full_ms);
        }
    }
    g_hd.palette_load(op.rec);
    if (g_battle_probe.tracking()) g_battle_probe.palette_load(op.rec);
    if (g_source_identity) id_clut(op.rec);
    remember_current_clut(op.rec, observe || locale_reuse);  // after queue_pre flushed any pending source writer
    // Even a wrapping write must cross 256 before wrapping at 512. Unknown
    // CPSM can reset a CPU shadow even when the GPU preserves the upper half.
    if ((op.rec[10] & 0xffffu) + (op.rec[10] >> 16) > 256 ||
        (cpsm != PSMCT32 && cpsm != PSMCT24 && cpsm != PSMCT16 && cpsm != PSMCT16S))
        ++g_clut_inheritance;
    if (native_latch) remember_native_clut(cbp, next);
    g_clut_use[next] = clut_unseen;
    g_clut_slot = g_clut_cursor = next;
    ++g_clut_loads;
}

void texflush() { ++g_texflushes; }

static bool authored_scene_frontier() {
    if (!g_pc_scene || g_mode==Mode::off || !hw::scene_authored_room()) return false;
    // The authored painter uses its own immutable images and only the PC
    // target. Pending palette-only work neither reads nor writes that target.
    // Leave it available for the next physical CLUT dispatch, with the same
    // slot order. Packed draws and uploads can feed the PC target (or its
    // admission), so they still have to be materialized before appending.
    if (g_image.active || !g_batch.prims.empty() || !g_batch.scene_only.empty() ||
        g_pre_has_upload)
        flush_all();
    if (g_image.active) return false;
    hw::scene_position(static_cast<std::uint32_t>(g_commands.size()));
    return true;
}

bool draw_authored_scene(const ::at1::effect_author::Group &group) {
    if (!authored_scene_frontier()) return false;
    return hw::append_authored_scene(hw::scene_attachment(),group);
}

bool draw_authored_scene_for_target(const ::at1::effect_author::Group &group,std::uint64_t frame,std::uint64_t zbuf) {
    // Same address and format units as make_setup, including PSMZ's high bits.
    const hw::SceneColorTarget color{std::uint32_t(frame&0x1ffu)*32u,std::uint32_t(frame>>16&63u),std::uint32_t(frame>>24&63u)};
    const auto zbp=std::uint32_t(zbuf&0x1ffu)*32u, zpsm=0x30u|std::uint32_t(zbuf>>24&15u);
    // Only a pending draw to this color bank can establish a missing
    // attachment. An IMAGE can update or invalidate one, but cannot open
    // it. Refuse an impossible target before splitting unrelated GS work.
    const auto &b=g_batch;
    const bool may_open=!b.prims.empty() && color==hw::SceneColorTarget{b.fbp,b.fbw,b.fpsm};
    if (!may_open && !hw::scene_has_attachment_for_buffers(color,zbp,zpsm)) return false;
    if (!authored_scene_frontier()) return false;
    const auto target=hw::scene_resume_attachment_for_buffers(color,zbp,zpsm);
    return target.generation && hw::append_authored_scene(target,group);
}

void flush() {
    if (g_mode == Mode::off) return;
    flush_all();
    submit();
    g_hd.publish_ready();
    wt::frame();
    if (stat::g_on) stat::frame_end();
    if (g_hd.enabled() && frame_count() % 300 == 0) g_hd.report();

    if (g_batch_log) {
        std::uint32_t runs = 0, prims = 0;
        for (int w = 0; w < kWhys; ++w) runs += g_why_runs[w], prims += g_why_prims[w];
        if (runs) {
            std::fprintf(stderr, "[batch] frame %llu: %u runs, %u shapes, ended by:", static_cast<unsigned long long>(frame_count()), runs, prims);
            for (int w = 0; w < kWhys; ++w)
                if (g_why_runs[w]) std::fprintf(stderr, " %s %u (%u shapes)", kWhyName[w], g_why_runs[w], g_why_prims[w]);
            std::fprintf(stderr, "; word test: %u asked, %u joined, %u real overlaps, %u not possible, processor time %.3f ms (asking %.3f, following %.3f)", g_exact.tests, g_exact.merged, g_exact.hazards, g_exact.refused, static_cast<double>(g_exact.ns[0] + g_exact.ns[1]) / 1e6, static_cast<double>(g_exact.ns[0]) / 1e6, static_cast<double>(g_exact.ns[1]) / 1e6);
            std::fprintf(stderr, "\n");
        }
        for (int w = 0; w < kWhys; ++w) g_why_runs[w] = g_why_prims[w] = 0;
        g_exact.tests = g_exact.merged = g_exact.hazards = g_exact.refused = 0;
        g_exact.ns[0] = g_exact.ns[1] = 0;
    }

}

void wait_idle() {
    flush_all();
    submit();
    post::drain();
    bool done = false;
    WGPUQueueWorkDoneCallbackInfo cb = WGPU_QUEUE_WORK_DONE_CALLBACK_INFO_INIT;
    cb.mode = WGPUCallbackMode_AllowProcessEvents;
    cb.callback = [](WGPUQueueWorkDoneStatus, WGPUStringView, void *flag, void *) { *static_cast<bool *>(flag) = true; };
    cb.userdata1 = &done;
    wgpuQueueOnSubmittedWorkDone(g_queue, cb);
    wait_until(done);
}

namespace {
struct PendingDownload {
    WGPUBuffer buffer = nullptr;
    std::uint64_t capacity = 0;
    std::uint8_t *memory = nullptr;
    std::uint32_t offset = 0, bytes = 0, serial = 0;
    bool busy = false, ready = false;
    bool cpu_snapshot = false, candidate = false;
    PageKey copy_key;
    std::array<std::uint8_t, kDownloadPageBytes> snapshot{};
    rb::Token profile;
    std::uint64_t map_from = 0;
    bool profile_map_open = false;
} g_pending;
} // namespace

void observe_download_profile() {
    if (!g_pending.profile_map_open || (g_pending.busy && !g_pending.ready)) return;
    rb::elapsed(g_pending.profile, rb::map_observed_ns, g_pending.map_from);
    if (!g_pending.ready) rb::add(g_pending.profile, rb::async_map_failure);
    g_pending.profile_map_open = false;
}

bool collect_download() {
    observe_download_profile();
    if (!g_pending.busy || !g_pending.ready) return false;
    rb::Scope copying(g_pending.profile, rb::copy_unmap_ns);
    const void *mapped = g_pending.cpu_snapshot ? g_pending.snapshot.data() :
        wgpuBufferGetConstMappedRange(g_pending.buffer, 0, g_pending.bytes);
    const bool copied = mapped && g_pending.memory;
    if (copied) {
        std::memcpy(g_pending.memory + g_pending.offset, mapped, g_pending.bytes);
        if (g_pending.candidate) page_cache_promote(g_pending.copy_key, mapped, g_pending.profile);
    } else if (!mapped) rb::add(g_pending.profile, rb::async_null_map);
    if (!g_pending.cpu_snapshot) wgpuBufferUnmap(g_pending.buffer);
    g_pending.busy = g_pending.ready = g_pending.cpu_snapshot = g_pending.candidate = false;
    g_pending.memory = nullptr;
    return copied;
}

void reset_downloads(bool cancel_pending) {
    g_current_clut.valid = false;
    g_native_clut_latches = {};
    reset_presentation(); // hard/soft GS reset and load invalidate fields as well as the source token
    page_cache_advance(g_download_page.lifecycle);
    if (!cancel_pending) return;
    // Retire the existing slot before its buffer/callback can be reused. Do not
    // deliver it into a reset/loaded mirror, even if MapAsync was already ready.
    g_pending.memory = nullptr;
    g_pending.candidate = false;
    while (g_pending.busy && !g_pending.ready) pump();
    collect_download();
}

bool download_async(std::uint8_t *memory, std::uint32_t offset, std::uint32_t bytes, std::uint32_t serial) {
    const auto profile = rb::render_token();
    rb::add(profile, rb::gpu_async_attempt);
    rb::add(profile, rb::serial, serial);
    collect_download();
    if (g_pending.busy) { rb::add(profile, rb::gpu_async_busy); return false; }
    rb::add(profile, rb::gpu_async_accept);
    rb::add(profile, rb::gpu_bytes, bytes);
    rb::add(profile, rb::gpu_offset, offset);
    rb::add(profile, rb::gpu_scale, g_scale);
    if (profile) rb::add(profile, rb::submit_mode, post::mode());
    const auto prepare_from = rb::clock_ns(profile);
    flush_all();
    { rb::Scope draining(profile, rb::gpu_drain_before_ns); post::drain(); }
    if (page_cache_lookup(offset, bytes, profile)) {
        g_pending.memory = memory;
        g_pending.offset = offset;
        g_pending.bytes = bytes;
        g_pending.serial = serial;
        g_pending.profile = profile;
        g_pending.busy = g_pending.ready = g_pending.cpu_snapshot = true;
        g_pending.candidate = false;
        g_pending.snapshot = g_download_page.bytes; // independent until matching finish/collect
        rb::add(profile, rb::page_cache_hit_async);
        rb::elapsed(profile, rb::gpu_prepare_ns, prepare_from);
        return true;
    }
    const bool candidate = page_cache_scope(offset, bytes);
    if (g_pending.capacity < bytes) {
        if (g_pending.buffer) wgpuBufferRelease(g_pending.buffer);
        g_pending.capacity = bytes;
        g_pending.buffer = make_buffer(bytes, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
    }
    if (g_scale != 1) dispatch_linear(kResolve, bytes / 4, push_params({offset / 4}));
    if (g_scale != 1) rb::add(profile, rb::resolve_words, bytes / 4);
    rb::elapsed(profile, rb::gpu_prepare_ns, prepare_from);
    { rb::Scope submitting(profile, rb::gpu_submit_ns); submit(nullptr, 0, {g_scale == 1 ? g_vram : g_scratch, g_pending.buffer, offset, bytes}); }
    g_pending.copy_key = page_key(offset); // copy admission, never completion-time revision
    g_pending.candidate = candidate;
    g_pending.cpu_snapshot = false;
    { rb::Scope draining(profile, rb::gpu_drain_after_ns); post::drain(); } // same fused encoder
    wt::Scope s(wt::kCopy);
    g_pending.memory = memory;
    g_pending.offset = offset;
    g_pending.bytes = bytes;
    g_pending.serial = serial;
    g_pending.busy = true;
    g_pending.ready = false;
    g_pending.profile = profile;
    g_pending.map_from = rb::clock_ns(profile);
    g_pending.profile_map_open = bool(profile);
    WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    cb.mode = WGPUCallbackMode_AllowProcessEvents;
    cb.callback = [](WGPUMapAsyncStatus status, WGPUStringView, void *, void *) {
        if (status == WGPUMapAsyncStatus_Success) g_pending.ready = true;
        else g_pending.busy = false;
    };
    rb::add(profile, rb::physical_maps);
    rb::add(profile, rb::physical_map_bytes, bytes);
    wgpuBufferMapAsync(g_pending.buffer, WGPUMapMode_Read, 0, bytes, cb);
    return true;
}

bool finish_download(std::uint32_t serial) {
    observe_download_profile();
    if (!g_pending.busy) { rb::add(rb::render_token(), rb::finish_missing); return false; }
    if (g_pending.serial != serial) { rb::add(rb::render_token(), rb::finish_serial_mismatch); return false; }
    const auto profile = g_pending.profile;
    const auto wait_from = rb::clock_ns(profile);
    const bool diagnose = readback_log_enabled();
    const auto started = diagnose ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    wt::Scope s(wt::kWait);
    while (g_pending.busy && !g_pending.ready) { rb::Scope polling(profile, rb::pump_ns); pump(); }
    rb::elapsed(profile, rb::async_wait_ns, wait_from);
    observe_download_profile();
    if (diagnose && log_slow_readback(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count())) std::fprintf(stderr, "[readback] async frame %llu serial %u bytes %u: wait %.3f ms\n",
        static_cast<unsigned long long>(frame_count()), serial, g_pending.bytes,
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
    const bool copied = collect_download();
    if (copied) rb::add(profile, rb::async_finish_success);
    return copied;
}

void download(std::uint8_t *memory, std::uint32_t offset, std::uint32_t bytes) {
    const auto profile = rb::render_token();
    rb::add(profile, rb::gpu_sync);
    rb::add(profile, rb::gpu_bytes, bytes);
    rb::add(profile, rb::gpu_offset, offset);
    rb::add(profile, rb::gpu_scale, g_scale);
    if (profile) rb::add(profile, rb::submit_mode, post::mode());
    const auto prepare_from = rb::clock_ns(profile);
    flush_all();
    { rb::Scope draining(profile, rb::gpu_drain_before_ns); post::drain(); }
    if (!g_pending.busy && page_cache_lookup(offset, bytes, profile)) {
        std::memcpy(memory + offset, g_download_page.bytes.data(), kDownloadPageBytes);
        rb::add(profile, rb::page_cache_hit_sync);
        rb::elapsed(profile, rb::gpu_prepare_ns, prepare_from);
        return;
    }
    const bool candidate = !g_pending.busy && page_cache_scope(offset, bytes);
    auto copy_key = page_key(offset);
    if (g_scale != 1) dispatch_linear(kResolve, bytes / 4, push_params({offset / 4}));
    if (g_scale != 1) rb::add(profile, rb::resolve_words, bytes / 4);
    rb::elapsed(profile, rb::gpu_prepare_ns, prepare_from);
    const bool copied = read_back(g_scale == 1 ? g_vram : g_scratch, bytes, memory + offset, offset, true, profile, &copy_key);
    if (candidate && copied) page_cache_promote(copy_key, memory + offset, profile);
}

std::span<const std::uint8_t> native_capture_page(std::uint32_t bank_offset, std::uint32_t page_offset) {
    if ((bank_offset != 0 && bank_offset != kNativeCaptureBankBytes) ||
        page_offset < bank_offset || page_offset - bank_offset >= kNativeCaptureBankBytes ||
        !g_readback || !readback_page_scope(page_offset, kDownloadPageBytes)) return {};
    auto &bank = g_native_capture_bank;
    flush_all();
    const auto profile = rb::render_token();
    auto key = page_key(bank_offset, kNativeCaptureBankBytes);
    if (!(bank.valid && bank.key == key && page_key_current(key) && page_cache_empty_work())) {
        // A cache hit already completed the copy of this exact revision. Each
        // overlapping write changes its page revisions before handoff, so hits
        // need not wait for a presentation-only job still in Finish or Present.
        { rb::Scope draining(profile, rb::gpu_drain_before_ns); post::drain(); }
        if (!bank.bytes) bank.bytes.reset(new (std::nothrow) std::uint8_t[kNativeCaptureBankBytes]);
        if (!bank.bytes) return {};
        bank.valid = false;
        // Completion may pump notifications, but never borrow a newer layout
        // or device identity for a copy already recorded into the command queue.
        // The headless scaled layout uses the same sample-zero resolve as
        // physical readback. Its asynchronous map has an independent buffer.
        if (g_scale != 1) {
            dispatch_linear(kResolve, kNativeCaptureBankBytes / 4, push_params({bank_offset / 4}));
            rb::add(profile, rb::resolve_words, kNativeCaptureBankBytes / 4);
        }
        const bool copied = read_back(g_scale == 1 ? g_vram : g_scratch,
                                      kNativeCaptureBankBytes, bank.bytes.get(), bank_offset, true,
                                      profile, &key);
        if (!copied || !page_key_current(key) ||
            !(readback_page_scope(page_offset, kDownloadPageBytes) && page_cache_empty_work())) return {};
        bank.key = key;
        bank.valid = true;
        bank.maps.fetch_add(1, std::memory_order_relaxed);
    }
    bank.pages.fetch_add(1, std::memory_order_relaxed);
    return {bank.bytes.get() + (page_offset - bank_offset), kDownloadPageBytes};
}

void read_state(std::vector<std::uint32_t> &vram, std::uint32_t &scale, std::vector<std::uint32_t> &clut) {
    flush_all();
    submit();
    scale = g_scale;
    vram.resize(static_cast<std::size_t>(kMemorySize / 4) * g_scale * g_scale);
    read_back(g_vram, vram.size() * 4, vram.data());
    clut.resize(kClutEntries);
    read_back(g_clut, kClutEntries * 4, clut.data(), static_cast<std::uint64_t>(g_clut_slot) * kClutEntries * 4);
}

void write_state(const std::vector<std::uint32_t> &vram, std::uint32_t scale, const std::vector<std::uint32_t> &clut) {
    reset_downloads(true); // before direct queue writes; canceled maps cannot deliver/promote
    wait_idle();
    scene_rgb_reset();
    if (stat::g_on) stat::state_loaded();
    reset_source_identities();  // memory and palette are new: nothing kept is valid
    g_hd.reset(); // states retain native pixels, but do not certify uploaded-only source materials
    g_texture_resident.transfers.clear(); // if idle had no commands, the full CPU arena remains usable
    g_texture_resident.clear_entries();
    g_battle_probe.reset();
    const std::size_t words = kMemorySize / 4;
    const std::uint32_t from = scale * scale, to = g_scale * g_scale;
    // A page counts as drawn by the GS when its samples differ within a texel; one that is the same in all of them was uploaded (or
    // is flat, which reads the same either way).
    std::fill(std::begin(g_rendered), std::end(g_rendered), false);
    if (from == to && to > 1 && vram.size() == words * to)
        for (std::size_t page = 0; page < 512; ++page)
            for (std::size_t w = page * 2048; w < (page + 1) * 2048 && !g_rendered[page]; ++w)
                for (std::uint32_t k = 1; k < to; ++k)
                    if (vram[w * to + k] != vram[w * to]) {
                        g_rendered[page] = true;
                        break;
                    }
    if (from == to && vram.size() == words * to) {
        ordered_scene_queue::write_buffer(g_queue, g_vram, 0, vram.data(), vram.size() * 4);
    } else {
        std::vector<std::uint32_t> layers(words * to);
        for (std::size_t w = 0; w < words; ++w)
            for (std::uint32_t k = 0; k < to; ++k) layers[w * to + k] = vram[w * from];
        ordered_scene_queue::write_buffer(g_queue, g_vram, 0, layers.data(), layers.size() * 4);
    }
    if (clut.size() >= kClutEntries) ordered_scene_queue::write_buffer(g_queue, g_clut, static_cast<std::uint64_t>(g_clut_slot) * kClutEntries * 4, clut.data(), kClutEntries * 4);
    hw::source_memory_written();
    fmv_written({0,kMemorySize});
    if (g_pc_scene) hw::scene_reset(true);
    wait_idle();
}

void stats() {
    const auto load = [](const auto &value) { return static_cast<unsigned long long>(value.load(std::memory_order_relaxed)); };
    const auto whole_hits=load(g_whole_upload_hits), whole_fills=load(g_whole_upload_fills), whole_fallbacks=load(g_whole_upload_fallbacks);
    if (const auto pages=load(g_native_capture_bank.pages))
        std::fprintf(stderr,"[native-capture-bank] pages=%llu bank_maps=%llu\n",pages,load(g_native_capture_bank.maps));
    if (const auto movies=load(g_fmv_native_draws))
        std::fprintf(stderr,"[native-fmv-render] admitted=%llu\n",movies);
    if (whole_hits || whole_fills || whole_fallbacks)
        std::fprintf(stderr,"[native-new-game-io] resident_reads=%llu host_uploads=%llu arena_fallback=%llu\n",
                     whole_hits, whole_fills, whole_fallbacks);
    std::fprintf(stderr,"[gpu] CLUT: %llu superseded direct-color dispatches omitted\n",
                 static_cast<unsigned long long>(g_clut_dispatches_covered));
    std::fprintf(stderr,"[gpu] CLUT: %llu loads replaced by native latch reuse\n",
                 static_cast<unsigned long long>(g_clut_native_rebound));
    if (g_clut_export_deferred || g_upload_export_deferred || g_copy_export_deferred)
        std::fprintf(stderr,"[gpu] native memory export deferred at %llu palette / %llu upload / %llu copy dispatches (disjoint physical pages)\n",
                     static_cast<unsigned long long>(g_clut_export_deferred), static_cast<unsigned long long>(g_upload_export_deferred),
                     static_cast<unsigned long long>(g_copy_export_deferred));
    if (g_wave_native_only_joined)
        std::fprintf(stderr,"[gpu] grouped %llu native-only surface strips without GS raster cuts\n",
                     static_cast<unsigned long long>(g_wave_native_only_joined));
    const auto &title=g_title_backdrop;
    if(load(title.one)||load(title.two)||load(title.direct)) {
        std::fprintf(stderr,"[native-title] admitted_one=%llu admitted_two=%llu admitted_direct=%llu layers=%llu content_hits=%llu content_misses=%llu\n",
                     load(title.one),load(title.two),load(title.direct),load(title.layers),load(title.hit),load(title.miss));
        for(unsigned i=1;i<g_title_io.size();++i) {
            const auto &io=g_title_io[i];
            if(load(io.host)||load(io.fills)||load(io.reads))
                std::fprintf(stderr,"[native-title-io] material=%u%s host_uploads=%llu resident_fills=%llu resident_reads=%llu\n",
                             i,i==17?"+":"",load(io.host),load(io.fills),load(io.reads));
        }
    }
    const auto hud_accepted = g_hud_accepted.load(std::memory_order_relaxed);
    const auto hud_refused = g_hud_refused.load(std::memory_order_relaxed);
    if(hud_accepted || hud_refused)
        std::fprintf(stderr,"[native-hud] admitted=%llu fallback=%llu (draw admission, not present count)\n",
            static_cast<unsigned long long>(hud_accepted),static_cast<unsigned long long>(hud_refused));
    if (g_mode == Mode::off) return;
    stat::report();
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
    std::fprintf(stderr, "[gpu] live submission limit=%u capture limit=%u oldest-fence waits=%llu partial-completions=%llu observer-overflows=%llu\n",
                 LiveSubmissions::limit(), LiveSubmissions::capture_limit,
                 static_cast<unsigned long long>(g_live_submissions.waits.load(std::memory_order_relaxed)),
                 static_cast<unsigned long long>(g_live_submissions.partial_retirements.load(std::memory_order_relaxed)),
                 static_cast<unsigned long long>(g_live_submissions.unobserved.load(std::memory_order_relaxed)));
    std::fprintf(stderr,"[gpu] CLUT: %llu requests, %llu current-slot reuses (generation-checked, no-HD/locale-only)\n",
                 static_cast<unsigned long long>(g_clut_requests),
                 static_cast<unsigned long long>(g_clut_reused - g_clut_native_rebound));
    std::fprintf(stderr, "[gpu] mipmaps: %llu setups (%llu shapes) read levels above 0, %llu setups (%llu shapes) only pick the filter per pixel\n",
                 static_cast<unsigned long long>(g_mip_setups), static_cast<unsigned long long>(g_mip_shapes), static_cast<unsigned long long>(g_filter_setups),
                 static_cast<unsigned long long>(g_filter_shapes));
}

void configure_surface() {
    require_live_device();
    post::drain();  // no present of the old swap chain may be in flight
    motion::clear();
    g_raster_seal = {};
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
    WGPUSurfaceConfiguration config = WGPU_SURFACE_CONFIGURATION_INIT;
    config.device = g_device;
    config.format = g_surface_format;
    config.usage = WGPUTextureUsage_RenderAttachment;
    config.width = std::max(g_surface_width, 1u);
    config.height = std::max(g_surface_height, 1u);
    config.presentMode = g_present_mode;
    config.alphaMode = WGPUCompositeAlphaMode_Auto;
    config.usage |= g_present_capture.extra_usage();
    WGPUSurfaceConfigurationExtras extras = {};
    if (g_frame_latency) {
        extras.chain.sType = static_cast<WGPUSType>(WGPUSType_SurfaceConfigurationExtras);
        extras.desiredMaximumFrameLatency = g_frame_latency;
        config.nextInChain = &extras.chain;
    }
    require_live_device();
    wgpuSurfaceConfigure(g_surface, &config);
}

const char *present_mode_name(WGPUPresentMode mode) {
    switch (mode) {
    case WGPUPresentMode_Fifo: return "Fifo";
    case WGPUPresentMode_FifoRelaxed: return "FifoRelaxed";
    case WGPUPresentMode_Immediate: return "Immediate";
    case WGPUPresentMode_Mailbox: return "Mailbox";
    default: return "?";
    }
}

// Matches the public player-settings ordinal. Auto never selects an unoffered
// mode. An unavailable preference tolerated at boot remains reversible.
constexpr std::array kWindowPresentModes{WGPUPresentMode_Undefined, WGPUPresentMode_Fifo,
    WGPUPresentMode_Mailbox, WGPUPresentMode_Immediate, WGPUPresentMode_FifoRelaxed};
static WGPUPresentMode choose_surface_mode(const WGPUSurfaceCapabilities &caps, int request, bool allow_auto) {
    const auto offered = [&](WGPUPresentMode mode) {
        for (std::size_t i=0;i<caps.presentModeCount;++i) if(caps.presentModes[i]==mode) return true;
        return false;
    };
    if (request<0 || request>=int(kWindowPresentModes.size())) return WGPUPresentMode_Undefined;
    if (request && offered(kWindowPresentModes[request])) return kWindowPresentModes[request];
    if (request && !allow_auto) return WGPUPresentMode_Undefined;
    // Default never opts into tearing. Immediate and relaxed FIFO remain
    // explicit requests, not a fallback or evidence of physical VRR.
    for (const auto mode:{WGPUPresentMode_Mailbox,WGPUPresentMode_Fifo})
        if (offered(mode)) return mode;
    return WGPUPresentMode_Undefined;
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
    WGPUSurfaceDescriptor sd = WGPU_SURFACE_DESCRIPTOR_INIT;
#if defined(_WIN32)
    WGPUSurfaceSourceWindowsHWND hwnd = WGPU_SURFACE_SOURCE_WINDOWS_HWND_INIT;
    if (target.kind != SurfaceTarget::Win32) {
        std::fprintf(stderr, "[gpu] surface attach refused: expected Win32 target, kind=%d\n", int(target.kind));
        return false;
    }
    hwnd.hinstance = target.display;
    hwnd.hwnd = target.surface;
    sd.nextInChain = &hwnd.chain;
#elif defined(__APPLE__)
    if (target.kind != SurfaceTarget::Metal || !target.surface) return false;
    WGPUSurfaceSourceMetalLayer metal = WGPU_SURFACE_SOURCE_METAL_LAYER_INIT;
    metal.layer = target.surface;
    sd.nextInChain = &metal.chain;
#else
    WGPUSurfaceSourceXlibWindow xlib = WGPU_SURFACE_SOURCE_XLIB_WINDOW_INIT;
    WGPUSurfaceSourceWaylandSurface wayland = WGPU_SURFACE_SOURCE_WAYLAND_SURFACE_INIT;
    if (target.kind == SurfaceTarget::X11) {
        xlib.display = target.display;
        xlib.window = target.window;
        sd.nextInChain = &xlib.chain;
    } else if (target.kind == SurfaceTarget::Wayland) {
        wayland.display = target.display;
        wayland.surface = target.surface;
        sd.nextInChain = &wayland.chain;
    } else {
        return false;
    }
#endif
    g_surface = wgpuInstanceCreateSurface(g_instance, &sd);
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
    WGPUSurfaceCapabilities caps = WGPU_SURFACE_CAPABILITIES_INIT;
    if (!surface_capabilities(g_adapter, caps)) {
        wgpuSurfaceCapabilitiesFreeMembers(caps);
        wgpuSurfaceRelease(g_surface);
        g_surface = nullptr;
        return false;
    }
    g_surface_format = caps.formats[0];
    for (std::size_t i = 0; i < caps.formatCount; ++i)
        if (caps.formats[i] == WGPUTextureFormat_BGRA8Unorm || caps.formats[i] == WGPUTextureFormat_RGBA8Unorm) {
            g_surface_format = caps.formats[i];
            break;
        }
    g_present_capture.configure(caps.usages, g_surface_format);
    g_boot_present_request = 0;
    if (std::string want = os::env("PS2_PRESENT_MODE"); !want.empty()) {
        for (char &c : want) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        const WGPUPresentMode asked = want == "fifo" ? WGPUPresentMode_Fifo : want == "relaxed" ? WGPUPresentMode_FifoRelaxed : want == "mailbox" ? WGPUPresentMode_Mailbox : want == "immediate" ? WGPUPresentMode_Immediate : WGPUPresentMode_Undefined;
        g_boot_present_request=int(std::find(kWindowPresentModes.begin(),kWindowPresentModes.end(),asked)-kWindowPresentModes.begin());
        if ((want != "auto" && !g_boot_present_request) ||
            (g_boot_present_request && choose_surface_mode(caps,g_boot_present_request,false)==WGPUPresentMode_Undefined))
            std::fprintf(stderr, "[gpu] PS2_PRESENT_MODE=%s unavailable; using Auto policy\n", want.c_str());
    }
    g_present_mode = choose_surface_mode(caps,g_boot_present_request,true);
    if (g_present_mode == WGPUPresentMode_Undefined) {
        std::fprintf(stderr, "[gpu] surface attach refused: no supported presentation mode for the request\n");
        wgpuSurfaceCapabilitiesFreeMembers(caps);
        wgpuSurfaceRelease(g_surface);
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
    wgpuSurfaceCapabilitiesFreeMembers(caps);
    g_surface_width = target.width;
    g_surface_height = target.height;
    configure_surface();

    WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
    source.code = view(kBlitShader);
    WGPUShaderModuleDescriptor md = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    md.nextInChain = &source.chain;
    WGPUShaderModule module = wgpuDeviceCreateShaderModule(g_device, &md);
    WGPUBindGroupLayoutEntry le[3] = {WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT};
    le[0].binding = 0;
    le[0].visibility = WGPUShaderStage_Fragment;
    le[0].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    le[1].binding = 1;
    le[1].visibility = WGPUShaderStage_Fragment;
    le[1].buffer.type = WGPUBufferBindingType_Uniform;
    le[2].binding = 2;
    le[2].visibility = WGPUShaderStage_Fragment;
    le[2].texture.sampleType = WGPUTextureSampleType_UnfilterableFloat;
    le[2].texture.viewDimension = WGPUTextureViewDimension_2D;
    WGPUBindGroupLayoutDescriptor ld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    ld.entryCount = 3;
    ld.entries = le;
    WGPUBindGroupLayout layout = wgpuDeviceCreateBindGroupLayout(g_device, &ld);
    WGPUPipelineLayoutDescriptor pld = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    pld.bindGroupLayoutCount = 1;
    pld.bindGroupLayouts = &layout;
    WGPUPipelineLayout pipeline_layout = wgpuDeviceCreatePipelineLayout(g_device, &pld);
    WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
    color.format = g_surface_format;
    WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
    fragment.module = module;
    fragment.entryPoint = view("fs");
    fragment.targetCount = 1;
    fragment.targets = &color;
    WGPURenderPipelineDescriptor rd = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    rd.layout = pipeline_layout;
    rd.vertex.module = module;
    rd.vertex.entryPoint = view("vs");
    rd.fragment = &fragment;
    g_blit = wgpuDeviceCreateRenderPipeline(g_device, &rd);
    wgpuShaderModuleRelease(module);
    wgpuPipelineLayoutRelease(pipeline_layout);
    g_blit_params = make_buffer(32, WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
    post::g_blit_valid = false;
    if (g_blit_layout) wgpuBindGroupLayoutRelease(g_blit_layout);
    g_blit_layout = layout;
    // Surface attachment can follow device recreation. Dummy resources are
    // cheap cold-path objects and must belong to this exact device/layout.
    if (g_blit_dummy_view) wgpuTextureViewRelease(g_blit_dummy_view);
    if (g_blit_dummy) wgpuTextureRelease(g_blit_dummy);
    g_blit_dummy_view = nullptr;
    g_blit_dummy = nullptr;
    {
        auto dummy = WGPU_TEXTURE_DESCRIPTOR_INIT;
        dummy.dimension = WGPUTextureDimension_2D; dummy.size = {1,1,1};
        dummy.format = WGPUTextureFormat_RGBA8Unorm; dummy.mipLevelCount = dummy.sampleCount = 1;
        dummy.usage = WGPUTextureUsage_TextureBinding;
        g_blit_dummy = wgpuDeviceCreateTexture(g_device,&dummy);
        if (g_blit_dummy) g_blit_dummy_view = wgpuTextureCreateView(g_blit_dummy,nullptr);
    }
    g_blit_group = g_blit_dummy_view ? make_blit_group(g_scratch) : nullptr;
    if (!g_blit || !g_blit_group) {
        std::fprintf(stderr, "[gpu] surface attach refused: blit pipeline creation failed\n");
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
        if (g_window_pipeline) wgpuRenderPipelineRelease(g_window_pipeline);
        if (g_window_layout) wgpuBindGroupLayoutRelease(g_window_layout);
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
    if (!g_surface || !g_blit || !g_pc_scene || g_device_lost.load(std::memory_order_acquire) || g_download_page.owner != std::this_thread::get_id())
        return "Native renderer unavailable";
    if (!width || !height || width>g_video_limits.maxTextureDimension2D || height>g_video_limits.maxTextureDimension2D)
        return "Drawable exceeds GPU limits";
    int checked=0;
    if (!native_video::render_percent(std::to_string(render_percent).c_str(),checked) || frame_latency<0 || frame_latency>8)
        return "Invalid live presentation setting";
    if (!window_scene_extents_fit(width, height, checked)) return "Render scale exceeds GPU limits";
    WGPUSurfaceCapabilities caps=WGPU_SURFACE_CAPABILITIES_INIT;
    const auto mode=surface_capabilities(g_adapter,caps) ? choose_surface_mode(caps,present_mode,present_mode==g_boot_present_request)
                                                        : WGPUPresentMode_Undefined;
    wgpuSurfaceCapabilitiesFreeMembers(caps);
    if (mode==WGPUPresentMode_Undefined) return "Presentation mode not supported by this surface";

    const auto latency=static_cast<std::uint32_t>(frame_latency);
    const bool reconfigure=width!=g_surface_width || height!=g_surface_height || mode!=g_present_mode || latency!=g_frame_latency;
    if (!reconfigure && checked==g_render_percent) return nullptr;
    motion::clear();
    g_raster_seal = {};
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
// wgpu-native (wgpu-core, FRAME_TIMEOUT_MS) waits at most 1 s inside and then answers Timeout; Outdated and Lost mean the swap chain has
// to be made again; Error means it is not configured; Occluded (Metal only) means the window is covered and nothing was acquired.
// A picture that did not come is dropped (the game goes on, the screen keeps the old picture); the swap chain is made again only for
// Outdated, Lost and Error, or after kTimeoutsBeforeReconfigure Timeouts in a row. Every problem (and every wait over kSlowMs) leaves a
// line in the log: the first 20, then every 100th.
constexpr double kSlowMs = 500.0;
constexpr unsigned kTimeoutsBeforeReconfigure = 3;

const char *acquire_status_name(unsigned status) {
    switch (status) {
    case WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal: return "SuccessOptimal";
    case WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal: return "SuccessSuboptimal";
    case WGPUSurfaceGetCurrentTextureStatus_Timeout: return "Timeout";
    case WGPUSurfaceGetCurrentTextureStatus_Outdated: return "Outdated";
    case WGPUSurfaceGetCurrentTextureStatus_Lost: return "Lost";
    case WGPUSurfaceGetCurrentTextureStatus_Error: return "Error";
    case WGPUSurfaceGetCurrentTextureStatus_Occluded: return "Occluded";
    default: return "unknown";
    }
}

// Notes one acquire (status and how long it took); returns true when the swap chain should be configured again.
bool note_acquire(unsigned status, double ms) {
    static unsigned problems = 0, timeouts_in_row = 0;
    const bool success = status == WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal || status == WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal;
    timeouts_in_row = status == WGPUSurfaceGetCurrentTextureStatus_Timeout ? timeouts_in_row + 1 : 0;
    bool reconfigure = false;
    if (!success) {
        reconfigure = status != WGPUSurfaceGetCurrentTextureStatus_Timeout
                      && status != WGPUSurfaceGetCurrentTextureStatus_Occluded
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

// The parameters of the display kernel (source_memory.wgsl): the picture of the main read circuit, where to put it in the scratch buffer, and the
// rectangle of the second read circuit that goes over it (all zero when there is none).
// Read scanout from canonical graphics memory.
void push_display(const DisplaySource &src, std::uint32_t param) {

    g_commands.push_back({kDisplay, (src.width * g_scale + 7) / 8, (src.height * g_scale + 7) / 8, param});
}

std::uint32_t display_params(const DisplaySource &src, std::uint32_t scratch_at) {
    const DisplayOverlay &o = src.overlay;
    return push_params({src.fbp, src.fbw, src.psm, src.dbx, src.dby, src.width, src.height, src.halved ? 1u : 0u, scratch_at,
                        o.active ? 1u : 0u, o.fbp, o.fbw, o.psm, o.dbx, o.dby, static_cast<std::uint32_t>(o.x), static_cast<std::uint32_t>(o.y), o.width, o.height});
}

static void report_raster(const DisplaySource &src, native_video::Rect rect) {
    // Only called when the native scene wasn't selected. Don't compare the
    // compatibility samples to a target they don't render, or count doubled field rows.
    static unsigned budget = 8;
    if (!g_render_percent || !budget || rect.width <= 0 || rect.height <= 0) return;
    const std::uint32_t rows = src.halved ? (src.height * g_scale + 1) / 2 : src.height * g_scale;
    const std::array key{src.width * g_scale, rows, static_cast<unsigned>(rect.width), static_cast<unsigned>(rect.height), unsigned(src.halved)};
    static std::array<std::uint32_t, 5> last{};
    if (key == last) return;
    last = key;
    --budget;
    std::fprintf(stderr, "[video] source-memory scanout import: %ux%u distinct samples%s -> %dx%d fitted output\n",
                 key[0], key[1], src.halved ? "/field" : "", rect.width, rect.height);
}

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

bool seal_pc_scene(const DisplaySource &src, native_video::Rect rect, std::uint32_t (&blit)[8],
                   std::uint64_t source_frame, bool non_movie_source, bool &target_wide, bool classic_stamp = false,
                   std::optional<::at1::camera::AspectRatio> next_scene_aspect = std::nullopt) {
    const auto prior = std::exchange(g_raster_seal,{});
    g_picture.texture_scene = false;
    g_picture.side_balloon={};
    g_picture.pointer_geometry.reset();
    const bool audit = capture_scene_audit(source_frame);
    if (!g_pc_scene) {
        retire_scene_texture();
        if (audit) {
            const std::uint32_t detail[6]{};
            audit_scene(source_frame, false, non_movie_source, blit, "PC scene disabled", detail, rect);
        }
        return false;
    }
    // `present` already flushed the draw batch. EE Return only publishes
    // the roster; the exact source can finish it after native intake.
    hw::scene_party_finish_source(source_frame,target_wide);
    bool sealed = false;
    const bool same_projection = g_hardware_scene_wide == target_wide;
    const auto *movie_bank=fmv_bank(src.fbp);
    const bool bank_layout = movie_bank && !src.halved && !src.overlay.active && !src.dbx && !src.dby &&
        src.fbw==at1_fmv::width/64 && (src.psm==PSMCT24 || src.psm==PSMCT32) &&
        src.width==at1_fmv::width && src.height==at1_fmv::height;
    const bool movie_layout = bank_layout && !target_wide && !non_movie_source;
    const bool movie=movie_layout && movie_bank->image && movie_bank->psm==src.psm;
    // A generic 4:3 stamp does not authorize a hold: the render owner must
    // see a fresh, certified FMV kick to the OTHER bank after the prior seal.
    // Reuse only the immutable seal, not working color/depth or the new film.
    const auto *other_bank=movie_layout ? fmv_bank(src.fbp==0 ? kFmvBankB : 0) : nullptr;
    const bool same_seal = bank_layout &&
        prior.frame && source_frame > prior.last_source_frame && source_frame - prior.last_source_frame == 1 &&
        src.fbp==prior.bp && src.psm==prior.psm && g_blit_layout &&
        (prior.texture_generation ? g_scene_texture.group && prior.texture_generation==g_scene_texture.texture.generation :
            prior.pixels==g_scene_pixels && g_scene_group) &&
        !g_fmv_seal.group &&
        g_surface_width==prior.surface_w && g_surface_height==prior.surface_h &&
        g_render_percent==prior.render_percent;
    const bool movie_hold = same_seal && prior.wide && g_options.widescreen && g_hardware_scene_wide && classic_stamp && other_bank &&
        !movie_bank->image && other_bank->image && other_bank->after_wide_seal==prior.frame;
    if (movie_hold) rect = prior.fitted;
    const auto size = native_video::scene_extent(rect.width, rect.height, g_render_percent);
    const bool fits = scene_extent_fits(size);
    const bool classic_gameplay = bank_layout && same_projection && !target_wide && !g_options.widescreen &&
        !classic_stamp && !src.movie_observed && !movie && (!other_bank || !other_bank->image);
    // Real progressive 4:3 scanout can also select a complete, clear-owned
    // sprite raster. Retained film data vetoes it even without a fresh kick.
    const bool classic_raster = src.gs_scanout && classic_gameplay && src.psm == PSMCT24 &&
        !movie_bank->image && wave_probe() != WaveProbe::off;
    // Retire working-scene continuity normally. The held seal needs no
    // live attachment; losing its working depth is not a scanout refusal.
    const auto scene = hw::scene_picture({src.fbp, src.fbw, src.psm, src.dbx, src.dby, src.width, src.height, 0,
                                         src.halved, src.overlay.active, source_frame, src.movie_observed, classic_gameplay, classic_raster},
                                         non_movie_source, audit && !movie_hold);
    const bool movie_waiting=audit && movie_layout && !movie && std::any_of(g_fmv_banks.begin(),g_fmv_banks.end(),
                                [](const FmvPicture &p) { return bool(p.image); });
    if (!movie_layout || (movie_bank->image && movie_bank->psm!=src.psm)) g_fmv_banks = {};
    // No new native writer owns this source. The original 4:3 bank can
    // stay on its already-rendered pixels only while that exact color is
    // unchanged. Revoke on guest writes even if a working shadow mirrors them.
    const bool classic_hold = same_seal && !prior.wide && !target_wide && !g_options.widescreen && !src.movie_observed &&
        !classic_stamp && !movie && !scene.width && (!prior.classic_raster || classic_raster);
    const bool hold = movie_hold || classic_hold;
    const native_video::SceneExtent produced=hold ? prior.raster : movie ? size :
        native_video::SceneExtent{scene.width,scene.height};
    // Extent changes belong to the next source. Seal the already completed
    // picture at its own resolution instead of dropping it during the switch.
    if ((hold || movie || same_projection) && scene_extent_fits(produced) && g_blit_layout) {
        const auto pitch=scene_copy_pitch(produced);
        const auto bytes = pitch * produced.height;
        bool texture = hold && prior.texture_generation && g_scene_texture.group;
        if (!hold && !movie) {
            hw::scene_position(static_cast<std::uint32_t>(g_commands.size()));
            WGPUBindGroup group = nullptr;
            auto owned = hw::scene_seal_texture([](WGPUTextureView view, void *out) {
                auto &result = *static_cast<WGPUBindGroup *>(out);
                if (g_scene_texture.group && g_scene_texture.texture.view==view) {
                    wgpuBindGroupAddRef(g_scene_texture.group);
                    result=g_scene_texture.group;
                } else {
                    result=make_blit_group(g_scratch,0,WGPU_WHOLE_SIZE,view);
                }
                return result!=nullptr;
            }, &group);
            if (owned) {
                retire_scene_texture();
                g_picture.side_balloon=owned.dialogue;
                g_picture.pointer_geometry=owned.geometry;
                g_scene_texture = {std::move(owned),group};
                texture = true;
            } else if (group) wgpuBindGroupRelease(group);
        }
        if (!texture && !hold && bytes > g_scene_capacity) {
            g_fmv_raster = {};
            if (g_scene_group) wgpuBindGroupRelease(g_scene_group);
            if (g_scene_pixels) wgpuBufferRelease(g_scene_pixels);
            g_scene_pixels = make_buffer(bytes, WGPUBufferUsage_CopyDst | WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc);
            g_scene_group = g_scene_pixels ? make_blit_group(g_scene_pixels,0,bytes) : nullptr;
            g_scene_capacity = g_scene_group ? bytes : 0;
        }
        if ((texture || g_scene_group) && (!movie || queue_fmv_seal(*movie_bank,produced,static_cast<std::uint32_t>(pitch/4)))) {
            if (movie_hold) {
                g_picture.aspect = prior.aspect;
                target_wide = true;
                blit[5] = static_cast<std::uint32_t>(rect.width);
                blit[6] = static_cast<std::uint32_t>(rect.height);
            } else if (!hold && !movie) {
                if (!texture) {
                    g_fmv_raster = {};
                    hw::scene_position(static_cast<std::uint32_t>(g_commands.size()));
                    hw::scene_seal(g_scene_pixels, static_cast<std::uint32_t>(pitch));
                }
            }
            if (movie_hold) {
                // The movie writer owns the other bank. Until scanout really
                // flips, retain this exact immutable generation across every
                // adjacent source. fmv_written still revokes it on any physical
                // overlap; no render failure can turn an old frame into a hold.
                g_raster_seal = prior;
                g_raster_seal.last_source_frame = source_frame;
            } else if (bank_layout && !movie && source_frame && !src.movie_observed &&
                ((target_wide && non_movie_source) || (!target_wide && !g_options.widescreen && !classic_stamp)))
                g_raster_seal = {source_frame,texture ? nullptr : g_scene_pixels,pages(src.fbp,src.fbw,src.psm,0,0,src.width-1,src.height-1),
                    src.fbp,src.psm,g_surface_width,g_surface_height,g_render_percent,rect,produced,target_wide,classic_raster,source_frame,
                    texture ? g_scene_texture.texture.generation : 0,g_picture.aspect};
            blit[0] = produced.width; blit[1] = produced.height; blit[2] = 0;
            blit[3] = static_cast<std::uint32_t>(pitch / 4); blit[4] = 0; blit[7] |= kBlitScene;
            if (texture) blit[7] |= kBlitTexture;
            g_picture.texture_scene = texture;
            sealed = true;
            static unsigned budget = 8;
            if (budget) {
                --budget;
                std::fprintf(stderr, "[pc-scene] frame %llu raster %ux%u -> %dx%d, %u guest triangles, %u RGBA8 replacements, %u sprites, %u native canvases\n",
                             static_cast<unsigned long long>(source_frame), produced.width, produced.height, rect.width, rect.height,
                             scene.triangles, scene.rgba8_draws, scene.sprites, scene.canvases);
            }
        }
    }
    if (!g_picture.texture_scene) retire_scene_texture();
    if (audit) {
        const char *reason = sealed ? (movie_hold ? "exact wide bank before FMV flip" : classic_hold ? "unchanged native 4:3 bank" : movie ? "certified native FMV" : scene.reason) : movie ? "native FMV seal unavailable" : movie_waiting ? "FMV scanout bank not certified" : !same_projection ? "source projection changed" : !fits ? "PC target exceeds limits" :
                             !scene.width ? scene.reason : "PC seal resources unavailable";
        audit_scene(source_frame, sealed, non_movie_source || (movie_hold && sealed), blit, reason, scene.detail, rect);
        const char *owner = !sealed ? "source-import" : movie_hold ? "fmv-hold" : classic_hold ? "classic-hold" :
                            movie ? "fmv" : g_picture.texture_scene ? "texture" : "packed";
        std::fprintf(stderr, "[at1-scene-bank] frame=%llu owner=%s fbp=%x fbw=%u psm=%02x candidate=%llu triangles=%u rgba8=%u sprites=%u canvases=%u\n",
                     static_cast<unsigned long long>(source_frame), owner, src.fbp, src.fbw, src.psm,
                     static_cast<unsigned long long>(scene.audit_bank), scene.triangles,
                     scene.rgba8_draws, scene.sprites, scene.canvases);
        if (sealed && scene.ct16_effects)
            std::fprintf(stderr, "[at1-scene-ct16] frame=%llu draws=%u\n",
                         static_cast<unsigned long long>(source_frame), scene.ct16_effects);
    }
    // Only source ingest ends a sequence; a timer repeat uses the sealed copy,
    // never the mutable color/depth attachments. Resize takes effect next source.
    const bool logical = !src.halved && !src.overlay.active && !src.dbx && !src.dby && src.width && src.width == src.fbw * 64u && src.height && src.height <= 2048;
    // Widescreen owners keep drawing at their configured projection during a
    // classic source. A movie cannot select that attachment, but the first
    // complete wide source after it doesn't inherit the movie's projection.
    const auto next_aspect = next_scene_aspect.value_or(g_options.widescreen ? ::at1::camera::wide_aspect : ::at1::camera::classic_aspect);
    const auto hardware_rect=native_video::fit(int(g_surface_width),int(g_surface_height),next_aspect);
    auto hardware=native_video::scene_extent(hardware_rect.width,hardware_rect.height,g_render_percent);
    if (!scene_extent_fits(hardware)) hardware={};
    native_scene_extent(fits ? size.width : 0, fits ? size.height : 0,
                     logical ? src.width : native_video::kAt1RasterWidth, logical ? src.height : native_video::kAt1RasterHeight,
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
    if (!g_surface) return false; // unhandled: the fallback caller still owns this source token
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
    const auto &encounter_target=encounter_retired.target;
    const auto encounter_field=encounter_retired.count>=2 && encounter_retired.count<=3
        ? hw::scene_encounter_field({encounter_target.bp,encounter_target.bw,encounter_target.psm}) : 0;
    const std::uint32_t current = field_base(g_field), previous = field_base(g_field + 1);
    static const bool weave_off = std::getenv("PS2_NO_DEINTERLACE") != nullptr;
    const auto prior_frame = g_picture.frame;
    const bool adjacent = (!frame && !prior_frame) || (frame > prior_frame && prior_frame && frame - prior_frame == 1);
    const bool blend = src.halved && g_have_previous && adjacent &&
                       native_pointer_source_timeline(source)==native_pointer_source_timeline(g_picture.pointer_source) &&
                       g_last_width == src.width && g_last_height == src.height && !weave_off;
    // An admitted native progressive picture owns a sealed color texture or
    // the packed scene buffer. Keep the original dispatch for field scanout
    // and explicit replay/benchmark observers; otherwise queue it only if
    // scene admission fails. The fallback still sees the current GS image.
    const bool keep_gs_display = src.halved;
    if (keep_gs_display) push_display(src, display_params(src, current));
    const bool requested_wide = aspect_override < 0 ? g_options.widescreen : aspect_override != 0;
    // The current scene was already recorded in this chart. Resizes fit it
    // without changing its projection; only the next scene takes the new chart.
    const auto world_aspect = g_hardware_scene_wide ? g_hardware_scene_aspect : ::at1::camera::wide_aspect;
    const auto source_aspect = requested_wide ? world_aspect : ::at1::camera::classic_aspect;
    auto rect = native_video::fit(int(g_surface_width), int(g_surface_height), source_aspect);
    std::uint32_t blit[8] = {src.width * g_scale, src.height * g_scale, current, previous, blend ? 1u : 0u,
                                  static_cast<std::uint32_t>(rect.width), static_cast<std::uint32_t>(rect.height),
                                  native_video::presentation_options(ps2::video_options(), g_render_percent != 0)};
    bool resolved_wide = requested_wide;
    g_picture.aspect = source_aspect;
    g_picture.pc_scene = seal_pc_scene(src, rect, blit, frame, aspect_override == 1, resolved_wide, aspect_override == 0, next_scene_aspect);
    const bool gs_display = keep_gs_display || !g_picture.pc_scene;
    if (!keep_gs_display && gs_display) push_display(src, display_params(src, current));
    // The canonical source is still original 4:3. Only a complete native
    // scene may fill the wide view; a refused/unsupported frame is pillarboxed.
    const bool widescreen = resolved_wide && g_picture.pc_scene;
    if (!widescreen) g_picture.aspect = ::at1::camera::classic_aspect;
    g_picture.source_viewport_matches = requested_wide == widescreen &&
        (!widescreen || !next_scene_aspect || g_picture.aspect == ::at1::camera::requested_aspect());
    if (!g_picture.pc_scene) {
        rect = original_output_rect();
        blit[5] = static_cast<std::uint32_t>(rect.width);
        blit[6] = static_cast<std::uint32_t>(rect.height);
        report_raster(src,rect);
    }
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
            display,{rect.x,rect.y,int(blit[5]),int(blit[6])},{src.fbp,src.fbw,src.psm},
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
        std::fprintf(stderr,"[at1-native-hud-seal] frame=%llu scanout=%x/%u/%u scene=%u wide=%u hud_frame=%llu hud_epoch=%llu encounter_frame=%llu\n",
            static_cast<unsigned long long>(frame),src.fbp,src.fbw,src.psm,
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
    ++g_field;
    // A progressive fallback or diagnostic display also writes scratch, but
    // does not provide an interlaced field for the next picture to blend.
    g_have_previous = gs_display && src.halved;
    g_last_width = src.width;
    g_last_height = src.height;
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
    WGPUSurfaceTexture st = WGPU_SURFACE_TEXTURE_INIT;
    const auto acquire_from = PresentLog::Clock::now();
    ps2::hitch::enter_present_stage("waiting for the next screen picture (wgpuSurfaceGetCurrentTexture)");
    const bool faked = fake.hit();
    if (faked && !fake.status) std::this_thread::sleep_for(std::chrono::seconds(12));
    if (faked && fake.status) st.status = static_cast<WGPUSurfaceGetCurrentTextureStatus>(fake.status);
    else {
        wt::Scope s(wt::kAcquire);
        require_live_device();
        const LiveStep step{LiveStep::acquire, "source-surface", frame, 0, g_live_submissions.size};
        wgpuSurfaceGetCurrentTexture(g_surface, &st);
    }
    ps2::hitch::enter_present_stage(nullptr);
    require_live_device(); // device loss is not a recoverable stale swapchain image
    const double acquire_ms = std::chrono::duration<double, std::milli>(PresentLog::Clock::now() - acquire_from).count();
    if (log.on) log.lap(log.acquire);
    const bool reconfigure = note_acquire(st.status, acquire_ms);
    if ((st.status != WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal && st.status != WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal) || !st.texture) {
        if (st.texture) wgpuTextureRelease(st.texture);
        submit();  // the chip still gets the work; only the screen misses this picture
        if (reconfigure) configure_surface();
        acknowledge_present(token, false);
        return true;
    }
    WGPUTextureView target = wgpuTextureCreateView(st.texture, nullptr);
    require_live_device(); // losing the device during view creation makes discard unsafe
    if (!target) {
        wgpuTextureRelease(st.texture);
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
        WGPUStatus status;
        ps2::hitch::enter_present_stage("presenting the picture (wgpuSurfacePresent)");
        {
            wt::Scope s(wt::kPresent);
            require_live_device();
            const LiveStep step{LiveStep::present, "source-surface", frame, 0, g_live_submissions.size};
            status = wgpuSurfacePresent(g_surface);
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
        wgpuTextureViewRelease(target);
        wgpuTextureRelease(st.texture);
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
    WGPUShaderModule module{};
    WGPUPipelineLayout pipeline_layout{};
    WGPURenderPipeline pipeline{};
    WGPUBindGroupLayout layout{};
    WGPUBindGroup group{};
    WGPUBuffer rect{},pixels{};
    ~OverlayAllocation() {
        if (group) wgpuBindGroupRelease(group);
        if (pixels) wgpuBufferRelease(pixels);
        if (rect) wgpuBufferRelease(rect);
        if (pipeline) wgpuRenderPipelineRelease(pipeline);
        if (pipeline_layout) wgpuPipelineLayoutRelease(pipeline_layout);
        if (layout) wgpuBindGroupLayoutRelease(layout);
        if (module) wgpuShaderModuleRelease(module);
    }
};

WGPUBuffer make_optional_overlay_buffer(std::uint64_t size,WGPUBufferUsage usage) {
    auto desc=WGPU_BUFFER_DESCRIPTOR_INIT;
    desc.size=size;desc.usage=usage;
    return wgpuDeviceCreateBuffer(g_device,&desc);
}

bool make_overlay_pipeline(OverlayAllocation &pending) {
    WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
    source.code = view(kOverlayShader);
    WGPUShaderModuleDescriptor md = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    md.nextInChain = &source.chain;
    pending.module = wgpuDeviceCreateShaderModule(g_device, &md);
    if (!pending.module) return false;
    WGPUBindGroupLayoutEntry le[2] = {WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT, WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT};
    le[0].binding = 0;
    le[0].visibility = WGPUShaderStage_Fragment;
    le[0].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
    le[1].binding = 1;
    le[1].visibility = WGPUShaderStage_Fragment;
    le[1].buffer.type = WGPUBufferBindingType_Uniform;
    WGPUBindGroupLayoutDescriptor ld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    ld.entryCount = 2;
    ld.entries = le;
    pending.layout = wgpuDeviceCreateBindGroupLayout(g_device, &ld);
    if (!pending.layout) return false;
    WGPUPipelineLayoutDescriptor pld = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    pld.bindGroupLayoutCount = 1;
    pld.bindGroupLayouts = &pending.layout;
    pending.pipeline_layout = wgpuDeviceCreatePipelineLayout(g_device, &pld);
    if (!pending.pipeline_layout) return false;
    WGPUBlendState blend = WGPU_BLEND_STATE_INIT;
    blend.color.operation = WGPUBlendOperation_Add;
    blend.color.srcFactor = WGPUBlendFactor_SrcAlpha;
    blend.color.dstFactor = WGPUBlendFactor_OneMinusSrcAlpha;
    blend.alpha.operation = WGPUBlendOperation_Add;
    blend.alpha.srcFactor = WGPUBlendFactor_One;
    blend.alpha.dstFactor = WGPUBlendFactor_OneMinusSrcAlpha;
    WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
    color.format = g_surface_format;
    color.blend = &blend;
    WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
    fragment.module = pending.module;
    fragment.entryPoint = view("fs");
    fragment.targetCount = 1;
    fragment.targets = &color;
    WGPURenderPipelineDescriptor rd = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    rd.layout = pending.pipeline_layout;
    rd.vertex.module = pending.module;
    rd.vertex.entryPoint = view("vs");
    rd.fragment = &fragment;
    pending.pipeline = wgpuDeviceCreateRenderPipeline(g_device, &rd);
    if (!pending.pipeline) return false;
    pending.rect = make_optional_overlay_buffer(16,WGPUBufferUsage_Uniform|WGPUBufferUsage_CopyDst);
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
        ShaderStartupScopes errors;
        OverlayAllocation pending;
        if (new_pipeline && !make_overlay_pipeline(pending)) { hide(); return; }
        const auto capacity=std::min(limit,std::max<std::uint64_t>(bytes,1u<<20));
        pending.pixels=make_optional_overlay_buffer(capacity,WGPUBufferUsage_Storage|WGPUBufferUsage_CopyDst);
        if (!pending.pixels) { hide(); return; }
        WGPUBindGroupEntry be[2] = {WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT};
        be[0].binding=0;be[0].buffer=pending.pixels;be[0].size=WGPU_WHOLE_SIZE;
        be[1].binding=1;be[1].buffer=new_pipeline?pending.rect:g_overlay.rect;be[1].size=16;
        auto bd=WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        bd.layout=new_pipeline?pending.layout:g_overlay.layout;bd.entryCount=2;bd.entries=be;
        pending.group=wgpuDeviceCreateBindGroup(g_device,&bd);
        if (!errors.finish() || !pending.group) { hide(); return; }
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
    ordered_scene_queue::write_buffer(g_queue,g_overlay.pixels,0,rgba,bytes);
    const std::uint32_t rect[4]={x,y,width,height};
    ordered_scene_queue::write_buffer(g_queue,g_overlay.rect,0,rect,sizeof rect);
    g_overlay.x=x;g_overlay.y=y;g_overlay.width=width;g_overlay.height=height;
    g_overlay.on=true;
    ++g_overlay_revision;
}

void suspend_presentation() {
    g_canonical_worker_source = 0;
    post::drain(); // completion must retire its own immutable token first
    g_fmv_raster = {};
    at1::window_ui::reset_presented();
    encounter::retirements={};
    g_pending_encounter_base={};
    g_picture.window.encounter_base.reset();
    g_raster_seal = {};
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
    g_fmv_banks = {};
    if (auto seal=std::exchange(g_fmv_seal,{}); seal.group) wgpuBindGroupRelease(seal.group);
    suspend_presentation();
    g_picture = {};
    retire_scene_texture();
    g_window_pictures.reset();
    g_hud_builder.reset();
    if (g_pc_scene) hw::scene_reset();
    g_field = g_last_width = g_last_height = 0;
    g_have_previous = false;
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
    words[7]=native_video::presentation_options(ps2::video_options(),g_render_percent!=0) |
        (picture.pc_scene ? kBlitScene : 0u) | (picture.texture_scene ? kBlitTexture : 0u);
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
    WGPUSurfaceTexture st = WGPU_SURFACE_TEXTURE_INIT;
    const auto acquire_from = PresentLog::Clock::now();
    const bool faked = fake.hit();
    if (faked && !fake.status) std::this_thread::sleep_for(std::chrono::seconds(12));
    if (faked && fake.status) st.status = static_cast<WGPUSurfaceGetCurrentTextureStatus>(fake.status);
    else {
        wt::Scope s(wt::kAcquire);
        require_live_device();
        const LiveStep step{LiveStep::acquire, "retained", picture.frame, 0, g_live_submissions.size};
        wgpuSurfaceGetCurrentTexture(g_surface, &st);
    }
    require_live_device();
    const double acquire_ms = std::chrono::duration<double, std::milli>(PresentLog::Clock::now() - acquire_from).count();
    const bool reconfigure = note_acquire(st.status, acquire_ms);
    if ((st.status != WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal && st.status != WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal) || !st.texture) {
        if (st.texture) wgpuTextureRelease(st.texture);
        source_ledger.record("acquire-failed",frame,0,picture.motion_deadline,st.status);
        if (reconfigure) configure_surface();
        acknowledge_present(frame, false);
        return PictureAdmission::rejected;
    }
    WGPUTextureView target = wgpuTextureCreateView(st.texture, nullptr);
    require_live_device();
    if (!target) {
        source_ledger.record("view-failed",frame,0,picture.motion_deadline);
        wgpuTextureRelease(st.texture);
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
    WGPUStatus status;
    require_live_device();
    {
        const LiveStep step{LiveStep::present, "retained", picture.frame, 0, g_live_submissions.size};
        wt::Scope s(wt::kPresent);
        status = wgpuSurfacePresent(g_surface);
    }
    require_presented(status, "retained", picture.frame);
    acknowledge_present(frame,true,g_encoded_window_receipts,picture.source_viewport_matches,picture.side_balloon,picture.pointer_geometry);
    if (g_present_capture.pending()) g_present_capture.complete(g_device, true);
    wgpuTextureViewRelease(target);
    wgpuTextureRelease(st.texture);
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
    const auto queue_draw=[&](std::span<const WGPUCommandBuffer> batch) {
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
                std::array<WGPUCommandBuffer,SceneMotionOutput::max_chunks> ordered{};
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
        if (motion::output->record(slot,hw::scene_motion_renderer(),[&](WGPUCommandBuffer cmd) {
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
    WGPUSurfaceTexture drawable=WGPU_SURFACE_TEXTURE_INIT;
    wgpuSurfaceGetCurrentTexture(g_surface,&drawable);
    require_live_device();
    if (!drawable.texture || (drawable.status!=WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal &&
                              drawable.status!=WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal)) {
        if (drawable.texture) wgpuTextureRelease(drawable.texture);
        motion::output->release_claim(slot);
        return PictureAdmission::rejected;
    }
    const auto view=wgpuTextureCreateView(drawable.texture,nullptr);
    require_live_device();
    if (!view) {
        wgpuTextureRelease(drawable.texture);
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
    const auto enc=wgpuDeviceCreateCommandEncoder(g_device,nullptr);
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
    const auto cmd=wgpuCommandEncoderFinish(enc,nullptr);
    require_live_device();
    const auto index=g_live_submissions.submit(cmd,"motion-blit",pair.after);
    motion::totals.blit_submitted+=fresh && index!=0;
    if (fresh) motion::output->consumed(bank,{g_live_submissions.epoch,index});
    else if (use_last) motion::output->consumed(motion::last_interior_target,{g_live_submissions.epoch,index});
    wgpuCommandBufferRelease(cmd);
    wgpuCommandEncoderRelease(enc);
    const auto result=wgpuSurfacePresent(g_surface);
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
    wgpuTextureViewRelease(view);
    wgpuTextureRelease(drawable.texture);
    if (fresh) {
        if (motion::early_slot.before==pair.before && motion::early_slot.after==pair.after &&
            motion::early_slot.ordinal==requested.ordinal) motion::early_slot={};
        const auto shown_ns=motion::ns(PresentationClock::now());
        g_motion_shown_successor_revision=right.revision;
        auto &latest=motion::last_interior;
        latest.picture=middle ? *middle : left;
        latest.picture.pointer_geometry=visible_ui;
        wgpuBindGroupAddRef(interior);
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
    // Legacy callers ask whether this invocation saw native success, not
    // whether a worker acquired the picture.
    return present_retained()==PictureAdmission::completed;
}

double busy_ms() {
    if (!g_measured) return 0.0;
    return static_cast<double>(g_measured_ns) / static_cast<double>(g_measured) * static_cast<double>(g_total_passes) / 1e6;
}

bool display(const DisplaySource &src, std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) {
    flush_all();
    const std::uint32_t param = display_params(src, 0);
    push_display(src, param);
    submit();
    width = src.width * g_scale;
    height = src.height * g_scale;
    rgba.resize(static_cast<std::size_t>(width) * height);
    if (read_back(g_scratch, rgba.size() * 4, rgba.data())) return true;
    rgba.clear();
    width = height = 0;
    return false;
}

}


