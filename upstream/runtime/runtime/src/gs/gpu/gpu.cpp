#include "rt_nearest_compat.hpp"
#include "isolated_replay.hpp"
#include "bounded_readback.hpp"
#include "at1_scene_provenance.hpp"
#include "at1_scene_capture.hpp"
#include "at1_scene_epoch.hpp"
#include "at1_atlas_dma.hpp"
#include "at1_q38_source.hpp"
#include "sprite_motion_candidate.hpp"
#include "sprite_texture_bounds.hpp"
#include "gpu.hpp"
#ifdef AT1_NATIVE_MODEL_SHADOW
#include "model_picture_evidence.hpp"
#endif
#include "ps2/at1_tail_trace.hpp"
#include "../readback_profile.hpp"
#include "hwdraw.hpp"
#include "native_bank_clear.hpp"
#include "overlay.hpp"
#include "setup.hpp"
#include "tiles.hpp"
#include "at1_hd_textures.hpp"
#include "at1_fmv_frame.hpp"
#include "at1_battle_materials.hpp"
#include "at1_battle_numbers.hpp"
#include "at1_hud_canvas.hpp"
#include "at1_hud_bridge.hpp"
#include "at1_battle_text.hpp"
#include "at1_battle_glyphs.hpp"
#include "at1_native_ui_bridge.hpp"
#include "replacement_stream.hpp"
#include "ps2/hitch.hpp"
#include "ps2/os.hpp"
#include "ps2/system.hpp"
#include "ps2/video.hpp"
#include "ps2/native_video.hpp"
#include "ps2/native_pointer.hpp"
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

extern const char kGsShader[];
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

// Pixels live in the two display-field regions, disjoint from draw/readback
// scratch. The render owner replaces this tuple after the previous submit and
// native surface attempt have completed.
struct RetainedPicture {
    bool available = false, widescreen = false;
    bool pc_scene = false, texture_scene = false, source_viewport_matches = true;
    std::uint64_t frame = 0;
    std::uint64_t revision = 0;
    std::uint64_t capture_frame = 0; // inline vblank has no queued pointer ACK token
    host_presentation::Clock::time_point capture_deadline{};
    host_presentation::Clock::time_point repeat_after{};
    std::uint32_t blit[8] = {};
#ifdef AT1_NATIVE_MODEL_SHADOW
    std::optional<hw::PictureModelPose> model_interval;
    std::uint64_t author_layout{};
    hw::SceneAuthoredHistory::SealedSuffix author_suffix; // deliberately not full scene coverage
#endif
} g_picture;
bool g_scheduled_presentation = false;
bool g_scheduled_window_visible = false;
bool g_scheduled_surface_visible = false;
bool g_midpoint_repeat_enabled=false,g_midpoint_encoded_plain=false;
std::atomic<std::uint64_t> g_midpoint_source_ack{0};
// Atomic only for terminal device-loss retirement from the submit worker.
std::atomic<std::uint64_t> g_pending_present_frame{0}, g_inflight_present_frame{0};
std::atomic<bool> g_present_inflight{false};
std::uint64_t g_inflight_retained_revision = 0;
std::atomic<std::uint64_t> g_retained_revision{0}, g_retained_presented{0}, g_retained_unique{0}, g_unseen_retired{0};

void retire_pending_picture(std::uint64_t replacing = 0) {
    if (const auto frame = g_pending_present_frame.exchange(0)) {
        ++g_unseen_retired;
        if (tail_trace::defer_slow_steps()) {
            const auto now=tail_trace::Clock::now();
            tail_trace::slow_journal().add("source-retire","retained",frame,replacing,0,now,now);
        }
        native_pointer_presented(frame, false);
    }
}
void start_present(std::uint64_t frame, bool retained_source = false) {
    g_inflight_retained_revision = retained_source ? g_picture.revision : 0;
    g_inflight_present_frame.store(frame);
    g_present_inflight.store(true);
}
// Presentation owner only: never read the EE's latest frame or mutable draw.
// Zero is an untracked redraw, not a submitted choice snapshot.
using WindowReceipts=std::array<at1::window_ui::PresentTicket,2>;
void acknowledge_present(std::uint64_t frame, bool success, WindowReceipts receipts={}, bool source_viewport_matches=true) {
    if (!g_present_inflight.exchange(false)) return; // terminal loss and completion cannot both retire it
    g_inflight_present_frame.store(0);
    if (g_inflight_retained_revision) {
        const auto prior = g_retained_presented.exchange(success ? g_inflight_retained_revision : 0);
        if (success && prior != g_inflight_retained_revision) ++g_retained_unique;
    }
    host_presentation::completed(success,frame);
    for(const auto &ticket:receipts)at1::window_ui::record_presented(ticket,success);
    if(g_midpoint_repeat_enabled&&frame)
        g_midpoint_source_ack.store(success&&source_viewport_matches&&g_midpoint_encoded_plain&&!receipts[0].frame&&!receipts[1].frame?frame:0);
    if (frame) native_pointer_presented(frame, success, source_viewport_matches);
}
void fail_lost_presentation() {
    if (g_present_inflight.exchange(false)) {
        const auto frame = g_inflight_present_frame.exchange(0);
        host_presentation::completed(false);
        if (frame) native_pointer_presented(frame, false);
    }
    retire_pending_picture();
}

enum Pipeline { kUpload, kCopyRead, kCopyWrite, kLoadClut, kDisplay, kRaster, kResolve, kSnapshot, kDecode, kNativeUi, kPipelines };
const char *const kEntryPoints[kPipelines] = {"upload", "copy_read", "copy_write", "load_clut", "display", "raster", "resolve", "snapshot", "decode", "native_ui"};

constexpr std::uint32_t kParamStride = 256;
constexpr std::uint32_t kClutSlots = 2048;
// Bound palette-heavy source submissions without shrinking the GPU slot ring.
constexpr std::uint32_t kClutSubmitLoads = 512;
// A rebound slot can be as old as the previous submit's first allocation.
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
static_assert(kPrimWords == tiles::kPrimWords, "the tile lists (tiles.cpp) read the shape records");
// word 1 of a shape: its kind (0 triangle, 1 sprite, 2 line, 3 point) in the low byte, and kUpscaledSource when its texture is an
// upscaled picture the GS drew (gs.wgsl reads both)
constexpr std::uint32_t kKindMask = 0xFFu, kUpscaledSource = 0x100u, kExactRtNearest = 0x200u;
static_assert(kKindMask == tiles::kKindMask, "the tile lists (tiles.cpp) read the shape records");
constexpr std::uint32_t kSetupWords = 40;  // 25 fields, then the texture, frame and depth formats as the shader needs them (fmt_words)
static_assert(kPrimWords==hse::kShapeWords && kSetupWords==hse::kSetupWords && kParamStride/4==hse::kParamWords);
constexpr std::uint32_t kMipWords = 8;     // the mipmap words of a setup, in a table beside the setups (Batch::mips, make_mip)
constexpr std::uint32_t kDecodedWords = 4u << 20;
constexpr std::uint32_t kDecodePrims = 64;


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
    std::fprintf(stderr, "[gpu] terminal device loss: refusing further native GPU work (no renderer fallback)\n");
    exit_failed_presentation();
}

void require_presented(WGPUStatus status, const char *route, std::uint64_t frame) {
    require_live_device();
    if (status == WGPUStatus_Success) return;
    // wgpu-native 29.0.1.1 returns Error without calling the device-loss
    // callback. It then treats a released image as unpresented and its discard
    // can abort across the C ABI on a lost device. This is not an acquisition
    // Timeout/Outdated: there is no usable image-lifetime result on this API.
    std::fprintf(stderr, "[gpu] terminal surface present failure: route=%s frame=%llu status=%u; refusing further native GPU work\n",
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
void retire_scene_texture() {
    if (g_scene_texture.group) wgpuBindGroupRelease(g_scene_texture.group);
    g_scene_texture = {};
}
struct OwnedMidpointRepeat {
    WGPUBindGroup group{};
    std::uint64_t frame{},serial_floor{};
    std::uint32_t surface_width{},surface_height{};
} g_owned_midpoint;
bool g_use_owned_midpoint=false; // scoped to each untracked repeat encode
void retire_owned_midpoint() {
    if(g_owned_midpoint.group)wgpuBindGroupRelease(g_owned_midpoint.group);
    g_owned_midpoint={};
}
WGPUBuffer g_scene_pixels = nullptr;
std::uint64_t g_scene_capacity = 0;
// The overlay (overlay.hpp): the quick menu's panel, drawn over the game's picture in the present pass with alpha blending. Its pixels
// sit in a storage buffer like everything else here (no texture: the same code on every native backend).
struct Overlay {
    WGPURenderPipeline pipeline = nullptr;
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
    std::shared_ptr<Payload> gpu;
};
at1::window_ui::Pictures<WindowLayer> g_window_pictures;
WGPURenderPipeline g_window_pipeline=nullptr;
WGPUTextureFormat g_window_format=WGPUTextureFormat_Undefined;
WGPUBindGroupLayout g_window_layout=nullptr;
WindowReceipts encode_window_ui(WGPURenderPassEncoder pass,at1::window_ui::FittedViewport fitted);
WindowReceipts g_encoded_window_receipts{}; // sync completion only; async copies into its job
std::uint32_t g_field = 0, g_last_width = 0, g_last_height = 0;
bool g_have_previous = false;
std::uint32_t g_scale = 1, g_copy_words = 1u << 20, g_field_words = 1u << 19;
int g_render_percent = 0; // nonzero only for output-driven primary startup with a drawable
std::uint32_t g_sharp_2d = 1;

std::uint32_t field_base(std::uint32_t field) { return g_copy_words + (field & 1u) * g_field_words; }

bool g_timestamps = false;
std::uint32_t g_vendor_id = 0;  // PCI vendor id of the chosen adapter (0x8086 Intel), 0 when unknown
WGPUQuerySet g_queries = nullptr;
WGPUBuffer g_query_resolve = nullptr, g_query_read = nullptr;
bool g_query_pending = false, g_query_ready = false;
std::uint64_t g_measured_ns = 0, g_measured = 0, g_total_passes = 0;
WGPUDevice g_device = nullptr;
WGPULimits g_video_limits = WGPU_LIMITS_INIT;
WGPUQueue g_queue = nullptr;
WGPUBuffer g_vram = nullptr, g_tables = nullptr, g_params = nullptr, g_data = nullptr, g_clut = nullptr, g_scratch = nullptr, g_readback = nullptr, g_decoded = nullptr;
std::uint32_t g_decoded_used = 0;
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
bool g_decode = true;
bool g_decode_batch = true;
std::uint64_t g_params_size = 0, g_data_size = 0;
WGPUBindGroupLayout g_layout = nullptr;
WGPUPipelineLayout g_pipeline_layout = nullptr;
WGPUBindGroup g_group = nullptr;
WGPUComputePipeline g_pipelines[kPipelines] = {};
// This variant can take as long as all the plain programs together on FXC.
// Compile it in parallel with them and join before starting the renderer.
WGPUComputePipeline g_raster_mip = nullptr;
WGPUComputePipeline g_raster_native = nullptr;
struct DenseEffectTarget {
    WGPUBuffer pixels = nullptr;
    WGPUTexture texture = nullptr;
    WGPUTextureView view = nullptr;
    std::uint32_t width = 0, height = 0, pitch = 0, depth_at = 0;
    ~DenseEffectTarget() {
        if (view) wgpuTextureViewRelease(view);
        if (texture) wgpuTextureRelease(texture);
        if (pixels) wgpuBufferRelease(pixels);
    }
};
struct Command {
    Pipeline pipeline;
    std::uint32_t x, y;
    std::uint32_t param;
    bool mip = false;  // kRaster only: the batch carries a mipmap table, so it needs the draw program built with HAS_MIP (g_raster_mip)
    bool covered_clut = false; // keep the command index for native interleaving
    bool covered_strips = false;
    std::uint32_t surface_strips = 0; // original primitive count, admitted before relocation
    std::shared_ptr<DenseEffectTarget> native_effect{};
    bool native_zero_clear = false;
    native_bank_clear::Fill bank_clear{};
    std::uint32_t primitives{};
};

// A batch carrying a mipmap table requires the HAS_MIP program.
WGPUComputePipeline pipeline_of(const Command &c) {
    if (!c.mip || c.pipeline != kRaster) return g_pipelines[c.pipeline];
    if (!g_raster_mip) {
        std::fprintf(stderr, "[gpu] mipmap draw program unavailable: refusing to ignore requested levels\n");
        std::exit(EXIT_FAILURE);
    }
    return g_raster_mip;
}

struct CommandInfo {
    std::size_t index;
    std::uint32_t values[8];
};
std::vector<CommandInfo> g_command_info;

// PS2_HITCH_LOG=<ms>: what the graphics chip was given between two pictures (commands and workgroups per kind, bytes of data), kept for the
// last few pictures, so a slow hand-over can say what the chip was busy with (the Intel driver has no timestamp queries here).
struct HitchWork {
    std::uint32_t commands[16] = {};
    std::uint64_t groups[16] = {};
    std::uint64_t arena_bytes = 0;
    std::uint32_t submits = 0;
};
HitchWork g_hitch_now, g_hitch_before[3];

// PS2_GPU_BENCH=<vblank>,<reps>: measuring aid (docs/speed.md, "Measuring the chip"). Keeps the chip work of the frame ending at that vblank, then replays it
// many times from the same starting memory and times it, kind of work by kind of work and drawing run by drawing run.
struct BenchInfo {
    std::size_t index = 0;
    std::uint32_t prims = 0, tiles = 0, entries = 0, snapshot = 0;
    std::uint32_t kinds[4] = {};  // triangles, sprites, lines, points
    std::uint32_t textured = 0, blended = 0, ztest = 0, zwrite = 0, atest = 0, bilinear = 0, fog = 0, date = 0;
    std::uint32_t fpsm = 0, tpsm = 0, setups = 0;
    double area = 0, bbox = 0;  // pixels the shapes cover (triangles: from their area, sprites: the rectangle) and pixels in their bounding boxes
};
struct BenchSubmit {
    std::vector<Command> commands;
    std::vector<std::uint32_t> params, arena;
    std::vector<BenchInfo> info;
    std::vector<isolated_replay::CacheWrite> cache_writes; // verifier-only owned per-submit versions
    std::uint64_t scene_submission=0;
    std::uint64_t scanout_frame{};
    std::vector<at1_scene_provenance::GpuReceipt> scene; // owned mapping, never enables interpolation
};
struct Bench {
    bool configured = false, capturing = false, done = false;
    std::uint64_t vblank = 0, reps = 20;
    std::vector<BenchSubmit> subs;
    WGPUBuffer vram_copy = nullptr;
} g_bench;
std::vector<BenchInfo> g_bench_info;
// Optional fixed-frame verifier, never the live presentation path. Unlike the
// legacy benchmark, it owns every shader resource and never restores live VRAM.
bool g_replay_verify=false;
std::unique_ptr<isolated_replay::Resources> g_replay;
std::vector<isolated_replay::CacheWrite> g_replay_writes;
std::uint64_t g_replay_capture_bytes=0;
const char *g_replay_refusal=nullptr;
std::array<WGPUBuffer,8> g_replay_sources{};
WGPUDevice g_replay_device{};
std::uint32_t g_replay_scale{};
std::size_t g_replay_first_frame_end{}; // exclusive render VBlank boundary
void replay_refuse(const char *why) {
    if(!g_replay_refusal)g_replay_refusal=why;
    g_replay_writes.clear();g_bench.subs.clear();
}
bool replay_reserve(std::uint64_t bytes) {
    constexpr auto limit=64ull<<20;
    if(g_replay_refusal)return false;
    if(bytes>limit||g_replay_capture_bytes>limit-bytes){replay_refuse("capture-budget");return false;}
    g_replay_capture_bytes+=bytes;return true;
}

std::uint64_t g_vblanks = 0;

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
    wgpuQueueWriteBuffer(queue, buffer, offset, data, size);
}
}  // namespace wt

std::FILE *g_profile_out = nullptr;
std::uint64_t g_profile_from = 0, g_profile_to = 0;
WGPUQuerySet g_profile_queries = nullptr;
WGPUBuffer g_profile_resolve = nullptr, g_profile_read = nullptr;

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

// Keep exact, already-admitted DDS payloads in a private GPU buffer. The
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
    void admit(std::uint32_t arena_word,const std::shared_ptr<const at1::hd::Image> &image,
               std::uint64_t generation,std::uint64_t serial,unsigned title_id=0) try {
        if(!buffer || !image || image->blocks.empty())return;
        const auto bytes=std::uint64_t(image->blocks.size())*4;
        if(bytes<4096 || bytes>capacity)return; // tiny copies cost more in queue bookkeeping
        const auto at=std::uint64_t(arena_word)*4;
        if(!transfers.empty() && at<transfers.back().arena+transfers.back().bytes) {
            // Sparse upload requires disjoint appended payloads. If a caller
            // violates that contract, an earlier copy could overwrite its CPU
            // bytes or warm the wrong contents. Keep the full ordinary upload.
            transfers.clear();clear_entries();return;
        }
        const auto found=entries.find(image->key);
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
            const bool exact=old && e.generation==generation && (old==image ||
                (old->width==image->width && old->height==image->height && old->format==image->format &&
                 old->art_profile==image->art_profile && old->blocks==image->blocks));
            if(exact) {
                if(initialized(e))transfers.push_back({at,e.offset,bytes,false,title_id});
                return;
            }
        }
        const auto alias=payload_keys.find(image->blocks.data());
        if(alias!=payload_keys.end()) {
            const auto retained=entries.find(alias->second);
            if(retained!=entries.end()) {
                const auto &e=retained->second;
                const auto owner=e.image.lock();
                if(owner && e.generation==generation && owner->blocks.data()==image->blocks.data() &&
                   owner->blocks.size()==image->blocks.size()) {
                    // Copy the lease before replacing a key: each alias still
                    // owns its descriptor, but consumes no additional GPU bytes.
                    const Entry shared{image,generation,e.serial,e.offset,e.warm_transfer};
                    entries.insert_or_assign(image->key,shared);
                    if(initialized(shared))transfers.push_back({at,shared.offset,bytes,false,title_id});
                    return;
                }
            }
        }
        if(bytes>capacity-used) {rollover=true;return;}
        // Never publish a cache entry unless its cold copy is also scheduled.
        if(transfers.size()==transfers.capacity())
            transfers.reserve(std::max<std::size_t>(16,transfers.capacity()*2));
        entries.insert_or_assign(image->key,Entry{image,generation,serial,used,transfers.size()});
        transfers.push_back({at,used,bytes,true,title_id});
        used+=bytes;
        // This optional index may allocate. Publish it only after the cold
        // transfer owns the bytes, so a failed insertion cannot expose an
        // uninitialized resident entry or change the ordinary upload fallback.
        payload_keys.insert_or_assign(image->blocks.data(),image->key);
    } catch(const std::bad_alloc &) {
        // The arena still contains this exact payload. Optional residency
        // must not affect draw admission or its replacement precedence.
    }
} g_texture_resident;

// Private whole-image material: content ownership is unrelated to guest
// pointers, VRAM page stamps, DDS lookup, and playhead/tint/opacity changes.
constexpr std::uint32_t kOwnedRgba = 0x204u;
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
    hw::TitleLayer batch_layer{};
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
    const std::uint32_t table[] = {at, image->width, image->height, 0, 0, image->width, image->height, kOwnedRgba};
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
struct FmvSeal {
    WGPUBindGroup group = nullptr;
    std::uint32_t width = 0, height = 0;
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

struct DenseEffectOwner {
    std::shared_ptr<DenseEffectTarget> target;
    Range footprint;
    std::uint32_t bp = 0, bw = 0, psm = 0, width = 0, height = 0;
    std::uint64_t generation = 0;
    bool zero_clear = false;
    bool immutable = false, reuse = false;
};
DenseEffectOwner g_dense_effect;
struct NativeEffectPaint {
    std::vector<std::uint32_t> draws;
    std::vector<std::uint64_t> inputs;
    std::shared_ptr<DenseEffectTarget> result;
};
std::deque<NativeEffectPaint> g_native_effect_paints;
struct DenseClassicOwner : DenseEffectOwner {
    Range depth;
    std::uint32_t zbp = 0, zpsm = 0;
    bool depth_ready = false;
};
DenseClassicOwner g_dense_classic;
std::shared_ptr<DenseEffectTarget> g_dense_classic_pool, g_dense_classic_to_seal;
std::shared_ptr<DenseEffectTarget> g_dense_effect_pool;
std::vector<std::shared_ptr<DenseEffectTarget>> g_dense_effect_reads;
std::uint64_t g_dense_generation = 0;
std::uint64_t g_dense_reused = 0;
std::uint32_t g_dense_scene_w = 0, g_dense_scene_h = 0, g_dense_logical_w = 0, g_dense_logical_h = 0;
bool g_scene_target_wide = false;
bool g_hardware_scene_wide = false;

void dense_effect_written(const Range &r) {
    if (r.hi<=r.lo) return;
    // GS swizzle wraps at 4 MiB. An unproved wrapped footprint must not
    // keep a low-address native version eligible for the next reader.
    const Range physical=r.hi>kMemorySize ? Range{0,kMemorySize} : r;
    if (g_dense_effect.target && g_dense_effect.footprint.overlaps(physical.lo,physical.hi)) g_dense_effect = {};
    if (g_dense_classic.target && (g_dense_classic.footprint.overlaps(physical.lo,physical.hi) ||
        (g_dense_classic.depth_ready && g_dense_classic.depth.overlaps(physical.lo,physical.hi)))) g_dense_classic = {};
}

void native_scene_extent(std::uint32_t w, std::uint32_t h, std::uint32_t sw, std::uint32_t sh, bool wide,
                         std::optional<native_video::SceneExtent> hardware = {}, bool hardware_wide = false) {
    if (g_dense_scene_w != w || g_dense_scene_h != h || g_dense_logical_w != sw || g_dense_logical_h != sh ||
        g_scene_target_wide != wide) {
        g_dense_effect = {};
        g_dense_effect_pool.reset();
        g_native_effect_paints.clear();
        g_dense_classic = {};
        g_dense_scene_w = w;
        g_dense_scene_h = h;
        g_dense_logical_w = sw;
        g_dense_logical_h = sh;
        g_scene_target_wide = wide;
    }
    const auto projected=hardware.value_or(native_video::SceneExtent{w,h});
    g_hardware_scene_wide=hardware?hardware_wide:wide;
    hw::scene_extent(projected.width,projected.height,sw,sh,g_hardware_scene_wide);
}

using tiles::Words;

// The shape records of the frame, in the order the batches were flushed, followed by the records of the open batch. draw() writes a record here once
// and the chip reads it from here: at submit this array goes into the data buffer right after the arena (place_shapes), so the records are not copied
// into the arena at flush any more. The open batch sees only its own records (`data()`, `size()` count from `begin`).
// The tile helper reads the records of the batches it builds while this thread goes on appending; when the array has to move to grow, the old block is
// kept until the next submit, where every job is finished (`retired`).
struct Shapes {
    Words words;
    std::size_t begin = 0;  // the first word of the open batch
    std::vector<std::unique_ptr<std::uint32_t[]>> retired;

    void append(const std::uint32_t *from, std::size_t count) {
        if (words.used + count > words.capacity) {
            std::size_t next = std::max<std::size_t>(words.capacity * 2, 1u << 20);
            while (next < words.used + count) next *= 2;
            auto bigger = std::make_unique_for_overwrite<std::uint32_t[]>(next);
            if (words.used) std::memcpy(bigger.get(), words.words.get(), words.used * 4);
            if (tiles::backlog()) retired.push_back(std::move(words.words));  // a job may still read the old block: keep it until submit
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
    // flush: the open batch's records stay for the chip; returns their first word
    std::uint32_t commit() {
        const std::size_t at = begin;
        begin = words.used;
        return static_cast<std::uint32_t>(at);
    }
    // submit, once every tile job is finished: the flushed records have been uploaded; the open batch's (if any) move to the front
    void restart() {
        const std::size_t open = size();
        if (open && begin) std::memmove(words.data(), words.data() + begin, open * 4);
        words.used = open;
        begin = 0;
        retired.clear();
    }
} g_shapes;
std::vector<std::uint32_t> g_shape_params;  // the parameter records of this submit's raster commands: word 1 (the records' offset) gets the arena's size added at submit
static const char *g_shader_backend = "webgpu";

// The submit thread. wgpu's part of a submit is the same work every frame: copying the frame's data into its staging memory
// (wgpuQueueWriteBuffer, 5 to 8 MB a frame in the fights), turning the recorded commands into the backend's command list
// (wgpuCommandEncoderFinish), the submit, and the present. On Direct3D 12 that is 1.5 to 2.5 ms of the drawing thread a frame. This
// thread does it instead, while the drawing thread goes on with the next frame: submit() records the commands and hands the encoder over,
// with the frame's arena, shape records and parameter records (swapped, not copied), and the surface texture to present.
// Exactness: the queue sees the same operations in the same order. Only one hand-over is in flight, and every other queue or surface
// operation (a buffer write, a read-back, the next acquire, a resize) waits for it first (drain()), so nothing can slip in between.
// PS2_GPU_SUBMIT_THREAD=1 turns it on (see platform defaults in mode()).
// Diagnostics that time the owning thread still use synchronous submission.
namespace post {
struct Job {
    WGPUCommandEncoder enc = nullptr;
    WGPUTexture texture = nullptr;  // present this surface texture after the submit (with its view)
    WGPUTextureView view = nullptr;
    std::uint64_t present_frame = 0;  // travels with this encoder/texture, never a later global frame
    std::uint64_t hse_submission = 0; // only qualified raster commands, never a present acknowledgement
    std::uint64_t trace_frame = 0, trace_commands = 0;
    const char *trace_route = "source-post";
    WindowReceipts window_receipts{};
    bool source_viewport_matches = true; // exact retained source geometry for this encoder
    rb::Token readback_profile;  // diagnostic identity only; no guest/scheduling state
    WGPUBuffer data = nullptr, params = nullptr;
    bool measure = false, writes = false;  // writes: the job writes the arena, shape and parameter records first
    bool blit = false;                     // and before them present()'s picture parameters
    std::uint32_t blit_words[8] = {};
    Arena arena;
    std::vector<ResidentTransfer> resident_transfers;
    Words shapes;
    std::size_t shape_words = 0;
    std::vector<std::array<std::uint32_t, kParamStride / 4>> records;
};
struct State {
    std::mutex mutex;
    std::condition_variable cv;
    bool busy = false;
    Job job;
    std::atomic<std::uint64_t> ns{0}, jobs{0};  // the thread's time in jobs, for PS2_GPU_WGPU_TIME
};
State *g_state = nullptr;  // made at the first hand-over and never freed (a detached thread may still wait on it at exit)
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
    std::array<hw::ScenePartySprite,160> party;
    unsigned party_count = 0;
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

// The shader's addr() (gs.wgsl) for the format words `f` of a setup (fmt_words): the word of graphics memory that texel or pixel (x, y) lives in.
std::uint32_t word_at(const std::uint32_t *f, std::uint32_t x, std::uint32_t y) {
    const std::uint32_t pws = f[3] & 15u, phs = (f[3] >> 4) & 15u, nbit = (f[3] >> 10) & 1u;
    const std::uint32_t n = g_swizzle[f[2] + ((y & ((1u << phs) - 1u)) << pws) + (x & ((1u << pws) - 1u))];
    const std::uint32_t a = f[0] + ((x >> pws) + (y >> phs) * f[1]) * 8192u + (n >> nbit);
    return (a & 0x3FFFFFu) >> 2;
}

constexpr std::uint32_t kExactPixels = 1024;  // the largest sprite whose pixels are listed word by word, and the most texels one sprite is asked about

// The whole texel coordinates (before the wrap mode, `lo` to `hi` on each axis) that the pixels of a sprite can read, worked out the way the draw program does it
// (shade_at, sample in gs.wgsl): a pixel's position is x + j / SCALE (upscaled, moved back by (1 - 1 / SCALE) / 2), the texture coordinate is linear in it, a nearest read takes floor(u) and a bilinear one the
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

int g_tile = 8;  // pixels along one side of a screen tile (one workgroup of the raster program): 8 was the cheaper of 16, 8 and 4 on the arena and hall test frames; PS2_TILE=4, 8 or 16 to try others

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
// Inserts advance through the ring contiguously. Entries used by this submit
// cannot be evicted, so at most one wrap (two dirty spans) fits before submit.
// Retain bytes in the existing CPU mirror, not a second per-image staging arena.
Range g_cache_dirty[2];

// The caller has drained the previous submit job. Its reads precede these writes;
// this submit's reads follow them, including the profile/capture/readback routes.
void cache_flush_writes() {
    for (Range &r : g_cache_dirty) {
        if (r.lo < r.hi) {
            if(g_replay_verify && g_bench.capturing && replay_reserve(r.hi-r.lo)) {
                try { g_replay_writes.push_back({r.lo,{g_cache_copy.begin()+r.lo/4,g_cache_copy.begin()+r.hi/4}}); }
                catch(const std::bad_alloc&){replay_refuse("cache-capture-allocation");}
            }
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

// gs.wgsl::copy_write wraps destination coordinates independently at 2048.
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
    dense_effect_written(r);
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

// ---- The decode cache -----------------------------------------------------------------------------------------------------
// Decoded textures stay in the first part of the decoded buffer (kCachedWords) across batches, submits and frames, and are used again while what
// they were decoded from is unchanged. "Unchanged" is decided by identities, tracked by the native decode cache
// again here for the painter: every 256-byte block of graphics memory has a number that is equal when its bytes are equal.
// - A host-to-local upload gives every block it writes completely a number made of where it wrote and which bytes: the upload cache's entry when
//   the bytes are in it (found there byte for byte), a hash of the bytes when the upload is too small for that cache, else a new number. So the same
//   upload again gives the same number whatever happened in between. A block it writes in part (an edge of the rectangle, or a format that keeps
//   bits of the word: 24-bit, 8H, 4HL, 4HH) mixes its old number in.
// - A draw, a local-to-local copy and a loaded state give every page they write a number nobody had (whole pages, a superset of what they write:
//   cheaper than blocks for the full-screen passes). Pages last written by a draw or a copy hold pictures: textures there are decoded per submit as
//   before (the transient part of the buffer) and not kept.
// - A palette load gives the groups of 16 entries it writes in its slot a number made of its parameters and the numbers of the blocks it reads; the
//   slot starts as a copy of the slot before it, as the load program does.
// A decoded texture is found again by its set-up words (base, width, format, size, palette format and start, TEXA, AEM), the folded numbers of every
// block its texels lie in and the numbers of the palette groups it reads. The numbers change in the order of the command stream: an upload or a palette
// load when it is queued (emit_all dispatches every queued one before the batch whose decodes are then planned), a draw after its batch, a copy when it
// is dispatched. Off with PS2_DECODE_CACHE=0; PS2_DECODE_CACHE_STAT=1 prints what it did every 300 frames.
constexpr std::uint32_t kCachedOrder = 23;  // 8 Mi words (32 MB), handed out in powers of two (a decoded texture is 2^(tw + th) words)
constexpr std::uint32_t kCachedWords = 1u << kCachedOrder;
bool g_dec_on = true, g_dec_small = true, g_dec_stat = false;

void fmt_words(std::uint32_t psm, std::uint32_t bp, std::uint32_t bw, std::uint32_t *out);
#include "at1_hd_gpu.inc"

std::uint64_t mix64(std::uint64_t a, std::uint64_t b) {
    std::uint64_t z = a ^ (b + 0x9E3779B97F4A7C15ull + (a << 6) + (a >> 2));
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

struct DecStat {
    std::uint64_t walks = 0, cells = 0, picture_walks = 0, asked = 0, found = 0, decoded = 0, decoded_words = 0, pictures = 0, picture_words = 0, evicted = 0, refused = 0, in_place = 0;
} g_dec_count;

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

// A palette load (`rec` as load_clut builds it: from slot, to slot, cbp, cpsm, csm, csa, 8-bit, cbw, cou, cov), as the load program in gs.wgsl does it.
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
    return g_dec_on && !g_swizzle.empty() &&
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

// The palette groups a set-up's texture reads (convert in gs.wgsl): 0 to 255 for 8-bit indices, the 16 entries at CSA for 4-bit ones.
std::uint64_t palette_id(const std::uint32_t *w) {
    const std::uint32_t psm = w[14];
    const bool eight = psm == 0x13 || psm == 0x1B, four = psm == 0x14 || psm == 0x24 || psm == 0x2C;
    if (!eight && !four) return 0;
    const std::array<std::uint64_t, 32> &s = g_id.slot[w[22] % kClutSlots];
    if (four) return mix64(s[w[17] & 15u], 4);
    std::uint64_t h = 8;
    for (std::uint32_t g = 0; g < 16; ++g) h = mix64(h, s[g]);
    return h;
}

// The folded numbers of the blocks a texture's texels lie in (2^tw x 2^th from its base); false when one of them holds a picture. A texture asked for
// again while none of its pages was written since gives the remembered answer; one that has a page drawn over as a whole since is a picture at once
// (the pages a texture lies in are remembered, they depend only on its base, width, format and size).
struct TexMemo {
    std::uint64_t ident = 0, seq = 0;
    std::array<std::uint32_t, 4> geometry{}; // exact base, pitch, format and extent, not their hash
    bool picture = false;
    std::vector<std::uint16_t> pages;
};
std::unordered_map<std::uint64_t, TexMemo> g_tex_memo;

bool texture_id(const std::uint32_t *w, std::uint64_t &ident) {
    const std::uint64_t key = mix64(mix64(mix64(w[12], w[13]), w[14]), w[15]);
    auto it = g_tex_memo.find(key);
    // The hash selects a memo, but only the exact descriptor certifies its
    // pages. An all-zero descriptor is valid and needs a populated witness.
    const bool same_geometry = it != g_tex_memo.end() && !it->second.pages.empty() &&
                               std::equal(w + 12, w + 16, it->second.geometry.begin());
    if (same_geometry) {
        const TexMemo &m = it->second;
        bool valid = true;
        for (std::uint16_t p : m.pages) {
            if (g_id.page_drawn[p] && g_id.page_seq[p] > g_id.block_write[p]) return false;  // every block of the page is drawn
            valid &= g_id.touched[p] <= m.seq;
        }
        if (valid) {
            ident = m.ident;
            return !m.picture;
        }
    } else if (it == g_tex_memo.end()) {
        if (g_tex_memo.size() >= 4096) g_tex_memo.clear();
        it = g_tex_memo.emplace(key, TexMemo{}).first;
    }
    TexMemo &m = it->second;
    m.seq = g_id.seq;
    std::uint64_t h = key;
    bool drawn = false;
    const std::uint32_t tw = w[15] & 0xFFu, th = w[15] >> 8;
    const std::uint32_t *f = w + 25;  // the texture's format words (fmt_words)
    const auto fold = [&](std::uint32_t b, auto, auto, auto, auto) {
        h = mix64(h, block_id(b, drawn));
    };
    if (same_geometry) {
        // Content changed, not its address layout. Re-fold every original
        // block visit (including aliases) without rebuilding the page set.
        for_cells(f, 0, 0, (1u << tw) - 1, (1u << th) - 1, fold);
    } else {
        std::copy(w + 12, w + 16, m.geometry.begin());
        m.pages.clear();
        for_cells(f, 0, 0, (1u << tw) - 1, (1u << th) - 1, [&](std::uint32_t b, auto x0, auto y0, auto x1, auto y1) {
            fold(b, x0, y0, x1, y1);
            const std::uint16_t p = static_cast<std::uint16_t>(b >> 5);
            if (m.pages.empty() || m.pages.back() != p) m.pages.push_back(p);
        });
        std::sort(m.pages.begin(), m.pages.end());
        m.pages.erase(std::unique(m.pages.begin(), m.pages.end()), m.pages.end());
    }
    m.ident = ident = h;
    m.picture = drawn;
    ++g_dec_count.walks;
    g_dec_count.picture_walks += drawn;
    g_dec_count.cells += (1ull << (tw + th)) * 32 / ((1ull << (f[3] & 15u)) << ((f[3] >> 4) & 15u));
    return !drawn;
}

// The decoded textures kept, and the free space of the kept part (a buddy allocator: a free block of 2^k words at an offset that is a multiple of it).
struct Kept {
    std::uint32_t key[8];
    std::uint64_t pal, ident, used, batch;
    std::uint32_t offset, order;
    bool live;
};
std::vector<Kept> g_kept;
std::vector<std::uint32_t> g_kept_free;
std::unordered_multimap<std::uint64_t, std::uint32_t> g_kept_index;
std::vector<std::uint32_t> g_space[kCachedOrder + 1];
std::uint64_t g_dec_batch = 0;

void key_of(const std::uint32_t *w, std::uint32_t *key) {
    static const int kWords[] = {12, 13, 14, 15, 16, 17, 20};
    for (int k = 0; k < 7; ++k) key[k] = w[kWords[k]];
    key[7] = w[0] & 32768u;  // AEM
}

std::uint64_t kept_hash(const std::uint32_t *key, std::uint64_t pal, std::uint64_t ident) {
    std::uint64_t h = mix64(pal, ident);
    for (int k = 0; k < 8; ++k) h = mix64(h, key[k]);
    return h;
}

void space_free(std::uint32_t offset, std::uint32_t order) {
    while (order < kCachedOrder) {
        std::vector<std::uint32_t> &list = g_space[order];
        const auto buddy = std::find(list.begin(), list.end(), offset ^ (1u << order));
        if (buddy == list.end()) break;
        *buddy = list.back();
        list.pop_back();
        offset &= ~(1u << order);
        ++order;
    }
    g_space[order].push_back(offset);
}

bool space_take(std::uint32_t order, std::uint32_t &offset) {
    std::uint32_t k = order;
    while (k <= kCachedOrder && g_space[k].empty()) ++k;
    if (k > kCachedOrder) return false;
    offset = g_space[k].back();
    g_space[k].pop_back();
    while (k > order) {  // split, keep the lower half
        --k;
        g_space[k].push_back(offset + (1u << k));
    }
    return true;
}

void kept_drop(std::uint32_t i) {
    Kept &e = g_kept[i];
    const auto [first, last] = g_kept_index.equal_range(kept_hash(e.key, e.pal, e.ident));
    for (auto it = first; it != last; ++it)
        if (it->second == i) {
            g_kept_index.erase(it);
            break;
        }
    space_free(e.offset, e.order);
    e.live = false;
    g_kept_free.push_back(i);
}

void dec_reset() {
    g_kept.clear();
    g_kept_free.clear();
    g_kept_index.clear();
    for (auto &list : g_space) list.clear();
    g_space[kCachedOrder].push_back(0);
    g_tex_memo.clear();
    if (g_id.slot.empty()) g_id.slot.assign(kClutSlots, {});
    everything_fresh();
}

// Room for 2^order words: the least recently used textures leave as needed (never one this batch reads; none at all while the frame is captured for
// PS2_GPU_BENCH, whose replays use what was kept before the frame and must find it unchanged).
bool kept_room(std::uint32_t order, std::uint32_t &offset) {
    for (;;) {
        if (space_take(order, offset)) return true;
        if (g_bench.capturing) return false;
        std::uint32_t victim = ~0u;
        for (std::uint32_t i = 0; i < g_kept.size(); ++i) {
            const Kept &e = g_kept[i];
            if (e.live && e.batch != g_dec_batch && (victim == ~0u || e.used < g_kept[victim].used)) victim = i;
        }
        if (victim == ~0u) return false;
        kept_drop(victim);
        ++g_dec_count.evicted;
    }
}

void dec_stat_frame() {
    if (!g_dec_stat || frame_count() % 300 != 0) return;
    const DecStat &c = g_dec_count;
    std::uint64_t live = 0, words = 0;
    for (const Kept &e : g_kept)
        if (e.live) ++live, words += 1ull << e.order;
    std::fprintf(stderr, "[decode-cache] frame %llu, last 300 frames: %llu asked, %llu found (%.1f %%), %llu decoded (%.1f MB), %llu pictures decoded (%.1f MB), %llu evicted, "
                         "%llu refused, %llu read in place; kept %llu (%.1f MB); %llu walks (%llu of pictures), %llu cells\n",
                 static_cast<unsigned long long>(frame_count()), static_cast<unsigned long long>(c.asked), static_cast<unsigned long long>(c.found),
                 c.asked ? 100.0 * static_cast<double>(c.found) / static_cast<double>(c.asked) : 0.0, static_cast<unsigned long long>(c.decoded),
                 static_cast<double>(c.decoded_words) * 4 / 1e6, static_cast<unsigned long long>(c.pictures), static_cast<double>(c.picture_words) * 4 / 1e6,
                 static_cast<unsigned long long>(c.evicted), static_cast<unsigned long long>(c.refused), static_cast<unsigned long long>(c.in_place), static_cast<unsigned long long>(live),
                 static_cast<double>(words) * 4 / 1e6, static_cast<unsigned long long>(c.walks), static_cast<unsigned long long>(c.picture_walks),
                 static_cast<unsigned long long>(c.cells));
    g_dec_count = DecStat{};
}

struct Decode {
    std::uint32_t setup, offset, words;
};
// The existing 256-byte decode uniform holds a header and 15 vec4 records.
constexpr std::size_t kDecodeBatchLimit = kParamStride / 16 - 1;
std::vector<Decode> g_decodes;   // the decodes this batch dispatches
std::vector<Decode> g_assigned;  // every decoded texture a setup of this batch reads, dispatched or kept, for setups that share it
std::vector<std::uint32_t> g_assigned_slots; // open-addressed indices into g_assigned; storage reused between batches
std::vector<double> g_setup_taps;  // per setup of the batch: pixels in the boxes of its shapes (plan_decodes, filled when first asked)
std::vector<bool> g_native_surface_setups;

constexpr int kDecodeKey[] = {12, 13, 14, 15, 16, 17, 20, 22};
constexpr std::size_t kDecodeIndexThreshold = 128;

std::uint32_t decode_assignment_hash(const std::uint32_t *w) {
    std::uint64_t hash = w[0] & 32768u;
    for (int k : kDecodeKey) hash = mix64(hash, w[k]);
    return static_cast<std::uint32_t>(hash);
}

// Keep the cold construction outside the per-setup admission loop so small
// and highly shared batches retain its compact scalar path.
[[gnu::noinline]] void index_assigned_decodes(const Batch &b, std::uint32_t setups) {
    std::size_t slots = 128;
    while (slots < std::size_t(setups) * 2) slots *= 2;
    g_assigned_slots.assign(slots, ~0u);
    const auto mask = static_cast<std::uint32_t>(slots - 1);
    for (std::uint32_t j = 0; j < g_assigned.size(); ++j) {
        auto slot = decode_assignment_hash(b.setups.data() + g_assigned[j].setup * kSetupWords) & mask;
        while (g_assigned_slots[slot] != ~0u) slot = (slot + 1) & mask;
        g_assigned_slots[slot] = j;
    }
}

void plan_decodes(std::uint32_t prims) {
    Batch &b = g_batch;
    g_decodes.clear();
    g_assigned.clear();
    g_assigned_slots.clear();
    g_setup_taps.clear();
    if (!g_decode) return;
    const bool big = prims > kDecodePrims, cache = g_dec_on;
    if (!big && !(cache && g_dec_small)) return;  // a small batch decodes nothing, but may read what is kept
    ++g_dec_batch;
    const std::uint32_t setups = static_cast<std::uint32_t>(b.setups.size() / kSetupWords);
    if (g_scale == 1 && g_pc_scene) {
        // The native sampler reads the original ordered target. A decoded
        // replacement loses that admission contract, even at one GS sample.
        g_native_surface_setups.assign(setups, false);
        for (std::uint32_t q = 0; q < prims; ++q) {
            const auto *shape = b.prims.data() + q * kPrimWords;
            if ((shape[1] & hw::kSceneRenderedTexture) && shape[0] < setups)
                g_native_surface_setups[shape[0]] = true;
        }
    } else g_native_surface_setups.clear();
    std::uint32_t *assignment_slots = nullptr;
    std::uint32_t assignment_mask = 0;
    for (std::uint32_t i = 0; i < setups; ++i) {
        std::uint32_t *w = b.setups.data() + i * kSetupWords;
        if (!(w[0] & 2u) || (!g_native_surface_setups.empty() && g_native_surface_setups[i])) continue;
        const std::uint32_t tw = w[15] & 0xFFu, th = w[15] >> 8;
        const std::uint32_t mu = (w[7] >> 24) & 3u, mv = (w[7] >> 26) & 3u;
        const auto inside = [](std::uint32_t mode, std::uint32_t region, std::uint32_t size) { return mode < 2 || ((region & 0x3FFu) < (1u << size) && (region >> 16) < (1u << size)); };
        // every set-up checks its own clamp or repeat region against the texture, also one that would share a decode (it reads past it otherwise)
        if (!inside(mu, w[18], tw) || !inside(mv, w[19], th)) continue;
        const auto same_texture = [&](const Decode &d) {
            const std::uint32_t *o = b.setups.data() + d.setup * kSetupWords;
            bool same = (o[0] & 32768u) == (w[0] & 32768u);
            for (int k : kDecodeKey) same = same && o[k] == w[k];
            return same;
        };
        bool shared = false;
        std::uint32_t assignment_slot = ~0u;
        if (!assignment_slots) {
            for (const Decode &d : g_assigned) if (same_texture(d)) {
                w[24] = d.offset; shared = true; break;
            }
        } else {
            assignment_slot = decode_assignment_hash(w) & assignment_mask;
            while (assignment_slots[assignment_slot] != ~0u) {
                const auto &d = g_assigned[assignment_slots[assignment_slot]];
                if (same_texture(d)) { w[24] = d.offset; shared = true; break; }
                assignment_slot = (assignment_slot + 1) & assignment_mask;
            }
        }
        if (shared) continue;
        const std::uint32_t words = 1u << (tw + th);
        const auto remember = [&](std::uint32_t offset) {
            const auto assigned = static_cast<std::uint32_t>(g_assigned.size());
            g_assigned.push_back({i, offset, words});
            if (assignment_slots) assignment_slots[assignment_slot] = assigned;
            else if (g_assigned.size() == kDecodeIndexThreshold && setups > kDecodeIndexThreshold) {
                // Shared batches keep the cheap scan; only successful,
                // distinct admissions build a half-full exact-key index.
                index_assigned_decodes(b, setups);
                assignment_slots = g_assigned_slots.data();
                assignment_mask = static_cast<std::uint32_t>(g_assigned_slots.size() - 1);
            }
        };
        // Decoding costs the chip about one read per texel of the whole texture, reading in place about one per tap of the pixels that use it.
        // A texture whose shapes cover few pixels is read in place, as a small batch's are (the same texels either way): Silent Hill 2 draws
        // its 512 x 512 palette pages with a few pixels per set-up and many palettes, and decoded 6 to 8 million texels a frame for that.
        // The pixels are the shapes' boxes (more than they cover), four taps each when filtered, and decoding wins from an eighth of the texels on.
        const auto worth = [&] {
            if (g_setup_taps.empty()) {
                g_setup_taps.assign(setups, 0.0);
                for (std::uint32_t q = 0; q < prims; ++q) {
                    const std::uint32_t *rec = b.prims.data() + q * kPrimWords;
                    if (rec[0] < setups)
                        g_setup_taps[rec[0]] += static_cast<double>((rec[3] & 0xFFFFu) - (rec[2] & 0xFFFFu) + 1) * static_cast<double>((rec[3] >> 16) - (rec[2] >> 16) + 1);
                }
            }
            const double taps = g_setup_taps[i] * ((w[0] & 16384u) ? 4.0 : 1.0) * g_scale * g_scale;
            return taps * 8.0 >= static_cast<double>(words);
        };
        if (cache && tw <= 10 && th <= 10) {
            std::uint64_t ident;
            if (texture_id(w, ident) && !(g_scale > 1 && rendered(pages(w[12], w[13], w[14], 0, 0, (1 << tw) - 1, (1 << th) - 1)))) {
                ++g_dec_count.asked;
                std::uint32_t key[8];
                key_of(w, key);
                const std::uint64_t pal = palette_id(w);
                const auto [first, last] = g_kept_index.equal_range(kept_hash(key, pal, ident));
                Kept *found = nullptr;
                for (auto it = first; it != last && !found; ++it) {
                    Kept &e = g_kept[it->second];
                    if (e.pal == pal && e.ident == ident && std::equal(key, key + 8, e.key)) found = &e;
                }
                if (found) {
                    ++g_dec_count.found;
                    found->used = g_serial;
                    found->batch = g_dec_batch;
                    w[24] = found->offset;
                    remember(found->offset);
                    continue;
                }
                if (!big) continue;
                if (!worth()) {
                    ++g_dec_count.in_place;
                    continue;
                }
                std::uint32_t offset;
                if (kept_room(tw + th, offset)) {
                    std::uint32_t at;
                    if (!g_kept_free.empty()) {
                        at = g_kept_free.back();
                        g_kept_free.pop_back();
                    } else {
                        at = static_cast<std::uint32_t>(g_kept.size());
                        g_kept.emplace_back();
                    }
                    Kept &e = g_kept[at];
                    std::copy(key, key + 8, e.key);
                    e.pal = pal, e.ident = ident, e.used = g_serial, e.batch = g_dec_batch, e.offset = offset, e.order = tw + th, e.live = true;
                    g_kept_index.emplace(kept_hash(key, pal, ident), at);
                    ++g_dec_count.decoded;
                    g_dec_count.decoded_words += words;
                    w[24] = offset;
                    g_decodes.push_back({i, offset, words});
                    remember(offset);
                    continue;
                }
                ++g_dec_count.refused;
            }
        }
        if (!big) continue;
        // a picture (or no room): decoded for this submit only, after the kept part
        if (!worth()) {
            ++g_dec_count.in_place;
            continue;
        }
        if (g_decoded_used + words > kDecodedWords) continue;
        if (g_scale > 1 && rendered(pages(w[12], w[13], w[14], 0, 0, (1 << tw) - 1, (1 << th) - 1))) continue;
        ++g_dec_count.pictures;
        g_dec_count.picture_words += words;
        w[24] = kCachedWords + g_decoded_used;
        g_decodes.push_back({i, w[24], words});
        remember(w[24]);
        g_decoded_used += words;
    }
}

void emit_decodes(std::uint32_t setup_offset) {
    const auto scalar = [&](const Decode &d) {
        dispatch_linear(kDecode, d.words, push_params({setup_offset + d.setup * kSetupWords, d.offset, d.words}));
    };
    if (!g_decode_batch || g_decodes.size() < 2) {
        for (const Decode &d : g_decodes) scalar(d);
        return;
    }
    const auto limit = g_video_limits.maxComputeWorkgroupsPerDimension;
    for (std::size_t first = 0; first < g_decodes.size();) {
        std::array<std::uint32_t, kParamStride / 4> params{};
        std::uint32_t groups = 0;
        std::size_t count = 0;
        // A flush's planned decodes read the same ordered VRAM and CLUT
        // versions and never read decoded memory. Only destinations must be
        // disjoint; VRAM ranges and even CLUT slots may overlap freely.
        for (; count < kDecodeBatchLimit && first + count < g_decodes.size(); ++count) {
            const auto &d = g_decodes[first + count];
            constexpr auto capacity = kCachedWords + kDecodedWords;
            if (!d.words || d.offset >= capacity || d.words > capacity - d.offset) break;
            const auto work = (d.words + 63) / 64;
            if (work > limit - groups) break;  // exact 1D grid, no extra workgroups
            const auto *begin = g_decodes.data() + first;
            if (std::any_of(begin, begin + count, [&](const Decode &o) {
                return o.offset < d.offset + d.words && d.offset < o.offset + o.words;
            })) break;
            const auto at = 4 + count * 4;
            params[at] = groups;
            params[at + 1] = setup_offset + d.setup * kSetupWords;
            params[at + 2] = d.offset;
            params[at + 3] = d.words;
            groups += work;
        }
        if (count < 2) {
            scalar(g_decodes[first++]);
            continue;
        }
        params[3] = static_cast<std::uint32_t>(count); // zero in the original scalar layout (gs.wgsl)
        const auto param = static_cast<std::uint32_t>(g_param_records.size());
        g_param_records.push_back(params);
        g_commands.push_back({kDecode, groups, 1, param});
        first += count;
    }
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
    if (!native_sprite_sampling::unit_texel_centers(setup,rec,bounds)) return false;
    // Title strips upload 640x32 pixels into a nominal 1024x32 texture. The
    // unused allocation tail is not sampled, and may belong to another target.
    const auto source=pages(setup[12],setup[13],setup[14],bounds[0]&65535u,bounds[1]&65535u,
                            bounds[0]>>16,bounds[1]>>16);
    if (source.lo>=source.hi || source.hi>kMemorySize) return false;
    // Positive upload provenance is stronger than the legacy page heuristic:
    // partial uploads may clear g_rendered, while CT24 preserves native alpha.
    // The certificate checks every physical 256-byte block, including the
    // final straddled page of an unaligned TBP. CT32 must also prove alpha.
    return g_scene_rgb_uploads.covers(source.lo,source.hi,setup[14]==PSMCT32);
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
    dispatch_linear(kSnapshot, words, push_params({lo, words}));
    return words;
}

void note_raster(std::uint32_t prims, std::uint32_t tiles, std::uint32_t entries, std::uint32_t snapshot) {
    if (g_bench.capturing && !g_replay_verify) {
        const Batch &b = g_batch;
        BenchInfo info;
        info.index = g_commands.size();
        info.prims = prims;
        info.tiles = tiles;
        info.entries = entries;
        info.snapshot = snapshot;
        info.setups = static_cast<std::uint32_t>(b.setups.size() / kSetupWords);
        info.fpsm = b.setups[3];
        info.tpsm = b.setups[14];
        for (std::uint32_t i = 0; i < prims; ++i) {
            const std::uint32_t *rec = b.prims.data() + i * kPrimWords;
            const std::uint32_t flags = b.setups[rec[0] * kSetupWords];
            ++info.kinds[rec[1] & 3u];
            const double bw = static_cast<double>((rec[3] & 0xFFFFu) - (rec[2] & 0xFFFFu) + 1), bh = static_cast<double>((rec[3] >> 16) - (rec[2] >> 16) + 1);
            info.bbox += bw * bh;
            info.area += (rec[1] & kKindMask) == 0 ? std::fabs(0.5 / static_cast<double>(u2f(rec[10]))) : bw * bh;
            info.textured += (flags & 2u) ? 1u : 0u;
            info.blended += (flags & 8u) ? 1u : 0u;
            info.ztest += (flags & 512u) ? 1u : 0u;
            info.zwrite += ((flags & 512u) && !(flags & 32u)) ? 1u : 0u;
            info.atest += (flags & 64u) ? 1u : 0u;
            info.bilinear += ((flags & 2u) && (flags & 16384u)) ? 1u : 0u;
            info.fog += (flags & 4u) ? 1u : 0u;
            info.date += (flags & 128u) ? 1u : 0u;
        }
        g_bench_info.push_back(info);
    }
    if (!g_profile_out) return;
    const Batch &b = g_batch;
    const std::uint32_t *first = b.setups.data();
    std::uint32_t textured = 0;
    for (std::uint32_t i = 0; i < prims; ++i) textured += (b.setups[b.prims[i * kPrimWords] * kSetupWords] & 2u) ? 1u : 0u;
    g_command_info.push_back({g_commands.size(), {prims, tiles, entries, snapshot, b.prims[1], first[3] | (first[14] << 8) | (first[6] << 16), first[0], textured}});
}

// The open batch's lists, started on the tile helper while the batch is still being drawn (tiles.hpp, kStreamStep); nullptr when there is none.
tiles::Job *g_stream = nullptr;

// The open batch's records are dropped, or move at a submit: its started lists are given up (flush_batch then builds them another way).
void drop_stream() {
    if (!g_stream) return;
    tiles::cancel(g_stream);
    g_stream = nullptr;
}

void reset_batch() {
    if(hse::raster_count && !g_shapes.empty())hse::raster_discard_open(g_serial,g_shapes.begin);
    drop_stream();
    Batch &b = g_batch;
    exact_reset();
    b.prims.clear();
    b.portrait_count = 0;
    b.party_count = 0;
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

// Puts the lists of a job the helper has finished into the arena and fills in the parameter record and the command that flush_batch left open for them.
void place_tiles(tiles::Job *job) {
    const tiles::Lists &lists = job->result;
    if (job->param >= g_param_records.size() || job->command >= g_commands.size()) {  // cannot happen; a started job always has its slots before it is finished
        std::fprintf(stderr, "[tiles] BAD job: parameter record %u of %zu, command %u of %zu\n", job->param, g_param_records.size(), job->command, g_commands.size());
        std::abort();
    }
    const std::uint32_t tile_offset = static_cast<std::uint32_t>(g_arena.size());
    std::memcpy(g_arena.grow(lists.words), job->lists.data(), static_cast<std::size_t>(lists.words) * 4);
    if (tiles::logging()) tiles::note_lists(job->lists.data(), lists);
    std::array<std::uint32_t, kParamStride / 4> &record = g_param_records[job->param];
    record[0] = tile_offset;
    record[3] = lists.tiles;
    record[4] = tile_offset + lists.tiles * 2 + 2;
    Command &c = g_commands[job->command];
    c.x = std::min(lists.tiles, 1024u);
    c.y = (lists.tiles + 1023) / 1024;
    tiles::release(job);
}

// Places the finished jobs, oldest first; with `all` it waits for the jobs that are not done yet.
void finish_tiles(bool all) {
    if (all) drop_stream();  // a submit while a batch is open: its records move to the front of the array (Shapes::restart)
    if (all) tiles::build_waiting();  // the jobs the helper has not reached: built here rather than waited for
    while (tiles::Job *job = tiles::next_finished(all)) place_tiles(job);
}

// The tile helper may build the lists (tiles.hpp); see flush_batch.
bool tiles_to_helper() { return tiles::threaded() && !g_bench.capturing && !g_profile_out; }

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

// The packed setups are shared by canonical raster/decode and native draws.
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
    if (!g_pc_scene || g_bench.configured || g_profile_out || hse::raster_count ||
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
            width>512 || height>512 || s[2]*64u>hw::kOwnedSpriteWidth ||
            r[24]>s[23] || (r[13]>>24)*std::max(s[20]&255u,(s[20]>>8)&255u)>128u*128u ||
            axis<0 || ((r[2]>>(16*axis))&65535u)!=((r[3]>>(16*axis))&65535u) ||
            (r[3]>>16)>=hw::kOwnedSpriteHeight ||
            (r[3]&65535u)>=s[2]*64u ||
            !wave_strip_fits(r,axis,width,height)) return false;
        if (s[12]!=b.setups[12] || s[13]!=b.setups[13] || s[15]!=b.setups[15]) return false;
    }
    return true;
}

static std::optional<Range> dense_texture_range(const std::uint32_t *s) {
    const auto tw=s[15]&255u, th=s[15]>>8;
    if (tw>11 || th>11) return {};
    const auto last=[](unsigned exp,unsigned mode,unsigned mm) {
        const unsigned mn=mm&65535u, mx=mm>>16;
        if (mode==2) return std::max(mn,mx); // REGION_CLAMP can exceed TEX0
        if (mode==3) return mn|mx;           // REGION_REPEAT: (v & mn) | mx
        return (1u<<exp)-1;
    };
    const auto tr=pages(s[12],s[13],s[14],0,0,last(tw,(s[7]>>24)&3u,s[18]),last(th,(s[7]>>26)&3u,s[19]));
    if (tr.hi>kMemorySize || tr.hi<=tr.lo) return {};
    return tr;
}

// Repeated paint of a complete CT16 texture is reusable, but the subsequent
// wave phase, draw order and screen-space depth test always execute afresh.
static NativeEffectPaint dense_effect_paint(const Batch &b, unsigned count) {
    NativeEffectPaint key;
    if (!g_dec_on || g_id.slot.empty() || count>96) return key;
    key.draws.reserve(std::size_t(count)*(kPrimWords+kSetupWords));
    // The caller already proved a full zero clear: its unbound TEX0/UV/alpha
    // history isn't an input. Geometry of all remaining kicks still is.
    key.draws={b.fbp,b.fbw,b.fpsm,b.prims.data()[6],b.prims.data()[7]};
    for (unsigned i=1;i<count;++i) {
        const auto *r=b.prims.data()+i*kPrimWords;
        const auto *s=b.setups.data()+r[0]*kSetupWords;
        key.draws.push_back(0); // compare actual setup below, not its index
        key.draws.insert(key.draws.end(),r+1,r+kPrimWords);
        if (s[0]&2u) {
            if (s[14]!=PSMT8 || s[22]>=g_id.slot.size()) return {};
            const auto tex=dense_texture_range(s);
            if (!tex) return {};
            for (auto page=tex->lo>>13;page<=(tex->hi-1)>>13;++page)
                key.inputs.push_back(g_id.touched[page]);
            const auto &palette=g_id.slot[s[22]];
            key.inputs.insert(key.inputs.end(),palette.begin(),palette.begin()+16);
        }
        for (unsigned w=0;w<kSetupWords;++w)
            key.draws.push_back(w==22 || w==24 ? 0 : s[w]); // slot / decoded cache allocation
    }
    return key;
}

// Only unaliased, fully initialized targets are owned. Canonical bytes remain
// available to guest transfers, palette loads and materials outside this route.
static DenseEffectOwner plan_dense_effect(const Batch &b, std::uint32_t count, bool simple) {
    if (!g_raster_native || !g_dense_scene_w || !g_dense_scene_h || !g_dense_logical_w ||
        !g_dense_logical_h || g_scale != 1 || b.zwrite || !simple || !count ||
        (b.fpsm != PSMCT16 && b.fpsm != PSMCT16S)) return {};
    const auto *r = b.prims.data();
    const auto *s = b.setups.data() + r[0] * kSetupWords;
    auto effect = g_dense_effect;
    if (effect.bp != b.fbp || effect.bw != b.fbw || effect.psm != b.fpsm) effect = {};
    effect.zero_clear = false;
    effect.reuse = false;
    const int x1 = u2f(r[6]) >= 1 && u2f(r[6]) <= 512 ? static_cast<int>(u2f(r[6])) : 0;
    const int y1 = u2f(r[7]) >= 1 && u2f(r[7]) <= 512 ? static_cast<int>(u2f(r[7])) : 0;
    // Untextured opaque sprite, all channels, no tests except a masked ALWAYS Z.
    if ((r[1] & kKindMask) == 1 && u2f(r[4]) == 0 && u2f(r[5]) == 0 &&
        x1 && y1 && u2f(r[6]) == x1 && u2f(r[7]) == y1 &&
        !(s[0] & (2u|4u|8u|16u|64u|128u|256u)) && !s[4] && !(s[7] >> 28) &&
        (!(s[0] & 512u) || ((s[0] & 32u) && ((s[7] >> 8) & 3u) == 1u)) &&
        !(s[10] & 65535u) && !(s[11] & 65535u) &&
        (s[10] >> 16) >= std::uint32_t(x1-1) && (s[11] >> 16) >= std::uint32_t(y1-1) &&
        std::uint32_t(x1) <= b.fbw * 64u && !(x1 & (x1-1)) && !(y1 & (y1-1))) {
        if (effect.width != static_cast<unsigned>(x1) || effect.height != static_cast<unsigned>(y1)) effect = {};
        effect.bp = b.fbp; effect.bw = b.fbw; effect.psm = b.fpsm;
        effect.width = x1; effect.height = y1;
        effect.footprint = pages(b.fbp, b.fbw, b.fpsm, 0, 0, x1-1, y1-1);
        effect.zero_clear = !r[12] && !r[13] && !(s[0] & 4096u); // zero RGBA, no FBA
    }
    if (!effect.width || b.minx < 0 || b.miny < 0 || b.maxx >= static_cast<int>(effect.width) ||
        b.maxy >= static_cast<int>(effect.height) || effect.footprint.hi > kMemorySize) return {};
    for (std::size_t i = 0; i < b.setups.size(); i += kSetupWords) {
        s = b.setups.data()+i;
        if (s[1] != effect.bp || s[2] != effect.bw || s[3] != effect.psm ||
            ((s[0] & 512u) && (!(s[0] & 32u) || ((s[7] >> 8) & 3u) != 1u))) return {};
        if (!(s[0] & 2u)) continue;
        const auto tr=dense_texture_range(s);
        if (!tr || effect.footprint.overlaps(tr->lo,tr->hi)) return {};
    }
    NativeEffectPaint paint;
    if (effect.zero_clear && count>1 && !g_bench.configured && !g_profile_out && !hse::raster_count)
        paint=dense_effect_paint(b,count);
    if (effect.immutable) {
        if (!effect.zero_clear) return {}; // a partial producer may not mutate a memoized version
        effect.target.reset();
        effect.immutable=false;
    }
    if (!paint.draws.empty()) {
        const auto cached=std::find_if(g_native_effect_paints.begin(),g_native_effect_paints.end(),[&](const auto &other) {
            return paint.draws==other.draws && paint.inputs==other.inputs;
        });
        if (cached!=g_native_effect_paints.end()) {
            effect.target=cached->result;
            effect.immutable=effect.reuse=true;
            effect.zero_clear=false;
            std::rotate(cached,cached+1,g_native_effect_paints.end());
            return effect;
        }
        effect.target.reset(); // an immutable result can't be published into the mutable pool
    }
    if (!effect.target) {
        const auto scaled = [](std::uint32_t a, std::uint32_t d, std::uint32_t s) -> std::uint32_t {
            return (std::uint64_t(a)*d + s-1)/s;
        };
        // Translucent render-to-texture material uses half the output's sample
        // density, never fewer samples than the original effect artwork. It
        // still rasterizes the original geometry on an independent lattice.
        const auto w = std::max(effect.width,scaled(effect.width,g_dense_scene_w,2u*g_dense_logical_w));
        const auto h = std::max(effect.height,scaled(effect.height,g_dense_scene_h,2u*g_dense_logical_h));
        const auto pitch = (w+63u)&~63u;
        const auto bytes = std::uint64_t(pitch)*h*4;
        if (!w || !h || w > g_video_limits.maxTextureDimension2D || h > g_video_limits.maxTextureDimension2D ||
            bytes > 32u*1024u*1024u || bytes > g_video_limits.maxStorageBufferBindingSize) return {};
        if (paint.draws.empty() && g_dense_effect_pool && g_dense_effect_pool->width == w && g_dense_effect_pool->height == h)
            effect.target = g_dense_effect_pool;
        else {
            auto t = std::make_shared<DenseEffectTarget>();
            t->width = w; t->height = h; t->pitch = pitch;
            WGPUBufferDescriptor bd = WGPU_BUFFER_DESCRIPTOR_INIT;
            bd.label = view("native CT16 packed color"); bd.size = bytes;
            bd.usage = WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst;
            t->pixels = wgpuDeviceCreateBuffer(g_device, &bd);
            WGPUTextureDescriptor td = WGPU_TEXTURE_DESCRIPTOR_INIT;
            td.label = view("native CT16 texture"); td.size = {w,h,1};
            td.format = WGPUTextureFormat_RGBA8Unorm;
            td.usage = WGPUTextureUsage_CopyDst | WGPUTextureUsage_TextureBinding;
            t->texture = wgpuDeviceCreateTexture(g_device, &td);
            if (t->texture) t->view = wgpuTextureCreateView(t->texture, nullptr);
            if (!t->pixels || !t->view) return {};
            effect.target=std::move(t);
            if (paint.draws.empty()) g_dense_effect_pool=effect.target;
        }
    }
    if (!paint.draws.empty() && std::uint64_t(effect.target->pitch)*effect.target->height*8u<=4u*1024u*1024u) {
        paint.result=effect.target;
        if (g_native_effect_paints.size()==8) g_native_effect_paints.pop_front();
        g_native_effect_paints.push_back(std::move(paint));
        effect.immutable=true;
    }
    return effect;
}

static hw::NativeEffect dense_effect_input(const Batch &b, const DenseEffectOwner &e) {
    if (!e.target) return {};
    for (std::size_t i = 0; i < b.setups.size(); i += kSetupWords) {
        const auto *s = b.setups.data()+i;
        if ((s[0]&2u) && s[12]==e.bp && s[13]==e.bw && s[14]==e.psm && (s[15]&255u)<32 && (s[15]>>8)<32 &&
            (1u<<(s[15]&255u))==e.width && (1u<<(s[15]>>8))==e.height) {
            if (g_dense_effect_reads.empty() || g_dense_effect_reads.back() != e.target)
                g_dense_effect_reads.push_back(e.target);
            return {e.target->view,e.generation,e.bp,e.bw,e.width,e.height,e.psm};
        }
    }
    return {};
}

// Independent ordered 4:3 attachment. Seed it only with a complete clear;
// never initialize host pixels by expanding samples from the guest image.
static DenseClassicOwner plan_dense_classic(const Batch &b, bool simple) {
    if (!g_raster_native || g_scene_target_wide || !g_dense_scene_w || !g_dense_scene_h ||
        !simple || (b.fpsm!=PSMCT24 && b.fpsm!=PSMCT32)) return {};
    const auto w=g_dense_logical_w, h=g_dense_logical_h;
    if (!w || !h || w!=b.fbw*64u || h>2048 || b.minx<0 || b.miny<0 ||
        b.maxx>=static_cast<int>(w) || b.maxy>=static_cast<int>(h)) return {};
    auto e=g_dense_classic;
    if (e.bp!=b.fbp || e.bw!=b.fbw || e.psm!=b.fpsm) e={};
    const auto *r=b.prims.data();
    const auto *s=b.setups.data()+r[0]*kSetupWords;
    const bool seed=(r[1]&kKindMask)==1 && u2f(r[4])==0 && u2f(r[5])==0 && u2f(r[6])>=w && u2f(r[7])>=h &&
        !(s[0]&(2u|4u|8u|64u|128u)) && !s[4] && !(s[7]>>28) && (!(s[0]&512u)||((s[7]>>8)&3u)==1u) &&
        !(s[10]&65535u) && !(s[11]&65535u) && (s[10]>>16)>=w-1 && (s[11]>>16)>=h-1;
    if (seed && (!e.target || ((s[0]&(512u|32u))==512u))) {
        e.bp=b.fbp; e.bw=b.fbw; e.psm=b.fpsm; e.width=w; e.height=h;
        e.footprint=pages(e.bp,e.bw,e.psm,0,0,w-1,h-1);
        e.depth_ready=(s[0]&(512u|32u))==512u;
        e.zbp=s[5]; e.zpsm=s[6];
        e.depth=e.depth_ready?pages(e.zbp,e.bw,e.zpsm,0,0,w-1,h-1):Range{};
    }
    if (!e.width || e.footprint.hi>kMemorySize || e.depth.hi>kMemorySize ||
        (e.depth_ready && e.footprint.overlaps(e.depth.lo,e.depth.hi))) return {};
    for (std::size_t at=0; at<b.setups.size(); at+=kSetupWords) {
        s=b.setups.data()+at;
        if (s[1]!=e.bp || s[2]!=e.bw || s[3]!=e.psm) return {};
        if ((s[0]&512u) && !((s[0]&32u)&&((s[7]>>8)&3u)==1u) &&
            (!e.depth_ready || e.zbp!=s[5] || e.zpsm!=s[6])) return {};
        if (!(s[0]&2u)) continue;
        const auto src=dense_texture_range(s);
        if (!src || e.footprint.overlaps(src->lo,src->hi) ||
            (e.depth_ready && e.depth.overlaps(src->lo,src->hi))) return {};
    }
    if (!e.target) e.target=g_dense_classic_pool;
    if (!e.target || e.target->width!=g_dense_scene_w || e.target->height!=g_dense_scene_h ||
        (e.depth_ready && !e.target->depth_at)) return {};
    return e;
}

static void trace_effect_shape(const Batch &b, unsigned count, const hw::NativeEffect &input,
                               bool strips, bool snapshot) {
    static unsigned budget = 24;
    if (!budget || strips || !input.view || !tail_trace::includes(frame_count())) return;
    --budget;
    const auto *r=b.prims.data();
    const auto *s=b.setups.data()+r[0]*kSetupWords;
    std::fprintf(stderr,"[at1-tail-effect-shape] frame=%llu n=%u axis=%d kind=%x flags=%x material=%x fb=%x/%x depth=%x/%x z=%x/%x rect=%.3f,%.3f,%.3f,%.3f uv=%.0f,%.0f,%.0f,%.0f snapshot=%u\n",
                 static_cast<unsigned long long>(frame_count()),count,wave_strip_axis(r),r[1],s[0],s[7],s[1],s[3],s[5],s[6],r[24],s[23],
                 u2f(r[4]),u2f(r[5]),u2f(r[6]),u2f(r[7]),u2f(r[15]),u2f(r[16]),u2f(r[18]),u2f(r[19]),unsigned(snapshot));
}

// At this frontier transfers/CLUT reads and texture decodes are already
// ordered, and the rest of the batch may still run in its original tile bins.
// Hoisting ordinal zero across tiles is valid only when later tiles cannot
// observe that write through a different address space or aliased coordinate.
static native_bank_clear::Fill plan_bank_clear(const Batch &b, unsigned prims, bool simple) {
    if (!prims || !simple || g_bench.configured || g_replay_verify || g_profile_out || hse::raster_count ||
        at1_scene_provenance::enabled.load(std::memory_order_relaxed)) return {};
    const auto *r = b.prims.data();
    auto fill = native_bank_clear::plan(r, b.setups.data()+r[0]*kSetupWords);
    if (!fill) return {};
    fill.only_draw = prims == 1;
    if (fill.only_draw) return fill;
    const auto end = fill.begin+fill.bytes;
    if (b.zwrite || b.minx < 0 || b.miny < static_cast<int>(r[2]>>16) ||
        b.maxx > static_cast<int>(r[3]&65535u) || b.maxy > static_cast<int>(r[3]>>16)) return {};
    for (std::size_t i=0; i<b.setups.size(); i+=kSetupWords) {
        const auto *s = b.setups.data()+i;
        if (s[1]!=b.fbp || s[2]!=b.fbw || s[3]!=b.fpsm) return {};
        if ((s[0]&512u) && ((s[7]>>8)&3u)>1u) {
            const auto z=pages(s[5],s[2],s[6],b.minx,b.miny,b.maxx,b.maxy);
            if (z.hi>kMemorySize || z.overlaps(fill.begin,end)) return {};
        }
        if (!(s[0]&2u)) continue;
        const auto tex=dense_texture_range(s);
        if (!tex || tex->overlaps(fill.begin,end)) return {};
    }
    return fill;
}

std::uint64_t g_native_bank_clears = 0, g_native_bank_raster_omitted = 0;

static hw::SceneBatch scene_input(const Batch &b,const std::uint32_t *shapes,std::uint32_t count) {
    hw::scene_position(static_cast<std::uint32_t>(g_commands.size()));
    return {shapes,count,b.setups.data(),static_cast<std::uint32_t>(b.setups.size()/kSetupWords),
        b.fbp,b.fbw,b.fpsm,b.zbp,b.zpsm,b.zte,b.zwrite,
        b.minx,b.miny,b.maxx,b.maxy,nullptr,0,frame_count()};
}

static void record_scene_input(const Batch &b,hw::SceneBatch batch,std::uint32_t material) {
    batch.audit_wide=batch.wide_only && scene_audit_includes(batch.frame);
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
    // The tile lists (tiles.cpp): which tiles every shape touches, and the table and lists the raster program reads. On a threaded run the helper builds them
    // while this thread goes on with the batch, and finish_tiles fills in what they are for (the numbers in the parameter record and the command) when they are
    // done; else they are built here, as they always were. The card path and the replay capture (PS2_GPU_BENCH) want the numbers at once, so they build here.
    finish_tiles(false);
    // A big batch whose lists the helper started while it was drawn (draw, kStreamStep): it gets the last records now (unless the lists are now wanted at once).
    if (g_stream && !tiles_to_helper()) drop_stream();
    tiles::Job *const streamed = g_stream;
    if (streamed) tiles::close(streamed, b.prims.data(), prims);
    g_stream = nullptr;
    // With kMaxBacklog jobs waiting the helper is behind (mostly on one big batch while many small ones follow): this batch's lists are then built here
    // at once instead of waiting for the oldest job, so neither thread waits for the other. A batch of a few shapes is built here too: handing it
    // over (and waking the helper) costs more than building it (the God of War ship fight ends about 100 batches a frame after one shape).
    tiles::Job *const job = streamed ? streamed
                            : tiles_to_helper() && prims >= tiles::kMinJob && tiles::backlog() < tiles::kMaxBacklog ? tiles::start(b.prims.data(), prims) : nullptr;
    if (g_title_backdrop.batch) g_decodes.clear();
    else plan_decodes(prims);
    const std::uint32_t prim_offset = static_cast<std::uint32_t>(b.prims.begin);  // the records stay where draw() wrote them (g_shapes, kept by commit() below); place_shapes adds the arena's size at submit
    for (std::size_t i = 0; i < b.setups.size(); i += kSetupWords) note_clut_setup(b.setups.data()+i);
    const std::uint32_t setup_offset = arena_append(b.setups.data(), b.setups.size() * 4);
    // The mipmap table only when a setup of the batch has one (the draw program then reads it for every setup; prm 9 is ~0 otherwise)
    const std::uint32_t mip_offset = b.any_mip && b.mips.size() / kMipWords == b.setups.size() / kSetupWords ? arena_append(b.mips.data(), b.mips.size() * 4) : 0xFFFFFFFFu;
    emit_decodes(setup_offset);
    std::uint32_t tile_offset = 0;
    tiles::Lists lists;
    if (!job) {
        const GifWork::Scope sample(GifWork::tiles);
        tile_offset = static_cast<std::uint32_t>(g_arena.size());
        lists = tiles::build_now(b.prims.data(), prims, [](void *, std::size_t words) { return g_arena.grow(words); }, nullptr);
        if (auto *work=GifWork::active) { work->tile_shapes+=prims; work->tile_refs+=lists.total; }
        if (tiles::logging()) tiles::note_lists(g_arena.data() + tile_offset, lists);
    }
    const std::uint32_t list_offset = tile_offset + lists.tiles * 2 + 2;
    std::uint32_t snapshot_lo, snapshot_hi;
    revalidate_batch_fringe(b,original_prims,original_setup_words,prims,hd_offset);
    const std::uint32_t snapshot = snapshot_batch(prims, snapshot_lo, snapshot_hi);
    const bool strips = snapshot_lo==snapshot_hi && wave_batch(b,prims,hd_offset);
    const auto dense_input = dense_effect_input(b,g_dense_effect);
    trace_effect_shape(b,prims,dense_input,strips,snapshot_lo!=snapshot_hi);
    const bool no_wave = strips && wave_probe()==WaveProbe::off;
    const bool simple_dense=snapshot_lo==snapshot_hi && mip_offset==~0u && hd_offset==~0u;
    auto dense = plan_dense_effect(b,prims,simple_dense);
    auto classic = plan_dense_classic(b,simple_dense && b.scene_only.empty());
    const DenseEffectOwner &producer = classic.target ? classic : dense;
    if (g_pc_scene && !no_wave) {
        const GifWork::Scope sample(GifWork::scene);
        const auto *scene_prims=b.prims.data();
        auto scene_count=prims;
        if (!b.scene_only.empty()) {
            // Only the PC pass sees the extra shapes; the GS tile bins and
            // its physical framebuffer remain completely unchanged.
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
        lb.fringe=same_ordinals ? planned_batch_fringe(b,original_prims,original_setup_words,prims,hd_offset) : nullptr;
        lb.surface_strips=strips;
        lb.native_effect=dense_input;
        lb.title_layer=g_title_backdrop.batch_layer;
        lb.party={b.party.data(),b.party_count};
        lb.party_ordinals_valid=!b.party_overflow && same_ordinals;
        record_scene_input(b,lb,hd_offset);
    }
    const auto *target = producer.target.get();
    const auto bank_clear = plan_bank_clear(b,prims,simple_dense && b.scene_only.empty() && !g_title_backdrop.batch);
    const std::uint32_t param = push_params({tile_offset, prim_offset, setup_offset, lists.tiles, list_offset, snapshot_lo, snapshot_hi, 1u, 0u, mip_offset, hd_offset,
        producer.width,producer.height,target?target->width:0,target?target->height:0,target?target->pitch:0,
        classic.target && classic.depth_ready ? target->depth_at : 0u,
        producer.zero_clear?1u:0u,bank_clear?1u:0u});
    note_raster(prims, lists.tiles, lists.total, snapshot);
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
    g_commands.push_back({kRaster, std::min(lists.tiles, 1024u), (lists.tiles + 1023) / 1024, param, mip_offset != 0xFFFFFFFFu});
    g_commands.back().surface_strips = strips && !classic.target && b.scene_only.empty() && prims<=hw::kSurfaceStripLimit ? prims : 0;
    g_commands.back().covered_strips = no_wave;
    g_commands.back().native_effect = producer.reuse ? nullptr : producer.target;
    g_commands.back().native_zero_clear = producer.zero_clear;
    g_commands.back().bank_clear = bank_clear;
    g_commands.back().primitives = prims;
    at1_scene_provenance::gpu_batch(g_serial,prim_offset,prims,static_cast<unsigned>(g_commands.size()-1),param);
    if(hse::raster_count)hse::raster_batch(g_serial,prim_offset,prims,static_cast<unsigned>(g_commands.size()-1),param,
        static_cast<unsigned>(b.setups.size()/kSetupWords),prims!=original_prims);
    g_shape_params.push_back(param);
    if (job) {  // the helper has the records; the slots wait for its numbers
        job->param = param;
        job->command = static_cast<std::uint32_t>(g_commands.size() - 1);
    }
    hd_written(pages(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy), b.fpsm);
    if (b.zwrite) hd_written(pages(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy), b.zpsm);
    mark_rendered(pages(b.fbp, b.fbw, b.fpsm, b.minx, b.miny, b.maxx, b.maxy));
    if (b.zwrite) mark_rendered(pages(b.zbp, b.fbw, b.zpsm, b.minx, b.miny, b.maxx, b.maxy));
    if (dense.target) {
        dense.generation = ++g_dense_generation;
        g_dense_reused += dense.reuse;
        if (scene_audit_includes(frame_count()))
            std::fprintf(stderr,"[at1-native-effect] frame=%llu bp=%x fed=%u logical=%ux%u raster=%ux%u generation=%llu reused=%u\n",
                static_cast<unsigned long long>(frame_count()),dense.bp,prims,dense.width,dense.height,
                dense.target->width,dense.target->height,static_cast<unsigned long long>(dense.generation),unsigned(dense.reuse));
        g_dense_effect = std::move(dense);
    }
    if (classic.target) g_dense_classic=std::move(classic);
    if (g_dec_on) {  // the decode cache: this batch's decodes saw memory as it was, its draws are writers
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

        if (clut) g_commands.push_back({kLoadClut, (count + 15) / 16, 1, push_params({offset, count})});  // one workgroup per 16 palette loads (CLUT_CHUNK in gs.wgsl)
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
                dense_effect_written(write.range);
                hw::scene_writer(g_pre[k].range.lo, g_pre[k].range.hi, g_pre[k].rec[2], g_pre[k].rec,
                    [](const std::initializer_list<std::uint32_t> &p) { return push_params(p) * kParamStride; });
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
std::atomic<std::uint64_t> g_fmv_list_draws{}, g_fmv_raster_draws{};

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
    if (n >= kCacheMinBytes) {
        const std::uint64_t key = content_key(bytes, n);
        bool cached = cache_find(key, bytes, n, offset);
        const bool reused = cached;
        if (!cached && (prefer_resident || ++g_cache_seen[key] >= 2)) {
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
    queue_pre(op);
    hd_bind_sources();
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
    if (g_dec_on) id_upload(op.rec, source ? mix64(g_cache_uid, 0xCAC4Eull) : n < kCacheMinBytes ? bytes_id(bytes, n) : fresh_id());  // after queue_pre flushed readers of the old bytes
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
            g_device_lost.load(std::memory_order_acquire) || g_bench.configured || g_profile_out ||
            g_commands.size()>UINT32_MAX) return {};
        const auto scene=hw::scene_attachment_for_color(owner);
        if (!scene.generation) return {};
        return {owner,scene,g_vram,g_serial,authored_scene::layout.load(std::memory_order_acquire),
                static_cast<std::uint32_t>(g_commands.size())};
    }

    bool append_band(const BandFrontier &expected,std::unique_ptr<Rgb24Compositor::BandPublication> work) const try {
        const auto current=band_frontier(expected.owner);
        if (!work || !current.scene.generation || expected.scene.generation!=current.scene.generation ||
            expected.scene.color!=current.scene.color || expected.scene.depth!=current.scene.depth ||
            expected.scene.width!=current.scene.width || expected.scene.height!=current.scene.height ||
            expected.scene.x_scale!=current.scene.x_scale ||
            expected.scene.logical_w!=current.scene.logical_w || expected.scene.logical_h!=current.scene.logical_h ||
            expected.packed!=current.packed || expected.serial!=current.serial || expected.layout!=current.layout ||
            expected.command!=current.command || !painter.band_ready(*work,current.packed,current.scene.color)) return false;
        auto owned=std::shared_ptr(std::move(work));
        hw::scene_position(current.command);
        // Numeric command index alone cannot order operations within a
        // frontier. Inserting both writes into this tape avoids even a
        // same-index native read overtaking the packed publication.
        return hw::scene_append(current.scene.generation,std::move(owned),[](WGPUCommandEncoder enc,
            std::span<const void *const> jobs) noexcept {
            for (const auto *job : jobs) {
                auto &band=*static_cast<const Rgb24Compositor::BandPublication *>(job);
                if (!Rgb24Compositor::record_committed_band(enc,band)) {
                    std::fputs("[gpu] committed native RGB24 band failed to encode\n",stderr);
                    std::abort();
                }
            }
        });
    } catch (const std::bad_alloc &) { return false; }

    bool append(std::unique_ptr<Rgb24Compositor::Recording> work) {
        const auto before=g_commands.size();
        // Those observers replay only the original raster tape. The source
        // must leave it intact if they own this frame.
        if (g_bench.configured || g_profile_out || !work || size == items.size() ||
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
// staging handles nor the CPU GS mirror are certificates. Guest submissions
// invalidate before handoff, including the profile path. The host-only retained
// picture blit cannot write VRAM and does not invalidate.
constexpr std::uint32_t kDownloadPageBytes = 8192;
struct PageKey {
    std::uint64_t lifecycle = 0, resource = 0, revision = 0;
    std::uint32_t scale = 0, offset = 0;
    WGPUBuffer vram = nullptr;
    bool operator==(const PageKey &) const = default;
};
struct DownloadPage {
    std::uint64_t lifecycle = 1, resource = 1, revision = 0;
    bool valid = false, exhausted = false;
    PageKey key;
    std::array<std::uint8_t, kDownloadPageBytes> bytes{};
    std::thread::id owner;
} g_download_page;

// Immutable read from an explicitly owned CT24 capture source. Copy one page
// back to the compatibility consumer at a time; the unobserved bytes never
// change its memory. Ordinary reads cannot opt into this lease by shape alone.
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
void page_cache_admit() { page_cache_advance(g_download_page.revision); }
void page_cache_resource_changed() { page_cache_advance(g_download_page.resource); }
PageKey page_key(std::uint32_t offset) {
    return {g_download_page.lifecycle, g_download_page.resource, g_download_page.revision, g_scale, offset, g_vram};
}
bool page_cache_scope(std::uint32_t offset, std::uint32_t bytes) {
    return page_cache_enabled() && !g_download_page.exhausted &&
        g_download_page.owner == std::this_thread::get_id() &&
        g_mode == Mode::primary && g_device && g_queue && g_vram && g_scratch &&
        !g_device_lost.load(std::memory_order_acquire) && g_scale >= 1 &&
        !g_bench.configured && !g_profile_out &&
        bytes == kDownloadPageBytes && offset % kDownloadPageBytes == 0 &&
        static_cast<std::uint64_t>(offset) + bytes <= kMemorySize;
}
bool page_cache_empty_work() {
    return g_commands.empty() && g_pre.empty() && g_batch.prims.empty() &&
        !g_stream && !tiles::backlog() && g_image.pending.empty() && !g_image.lead_bits &&
        !post::g_blit_pending;
}
bool page_cache_lookup(std::uint32_t offset, std::uint32_t bytes, rb::Token profile) {
    if (!page_cache_scope(offset, bytes) || !page_cache_empty_work()) {
        rb::add(profile, rb::page_cache_refused);
        return false;
    }
    if (!g_download_page.valid || !(g_download_page.key == page_key(offset))) {
        rb::add(profile, rb::page_cache_miss);
        return false;
    }
    return true;
}
void page_cache_promote(const PageKey &key, const void *bytes, rb::Token profile) {
    if (!page_cache_scope(key.offset, kDownloadPageBytes) || !(key == page_key(key.offset))) return;
    std::memcpy(g_download_page.bytes.data(), bytes, kDownloadPageBytes);
    g_download_page.key = key;
    g_download_page.valid = true;
    rb::add(profile, rb::page_cache_insert);
}

void on_error(WGPUDevice const *, WGPUErrorType type, WGPUStringView message, void *, void *) {
    const auto bytes = message.data ? (message.length == WGPU_STRLEN ? std::strlen(message.data) : message.length) : 0;
    std::fprintf(stderr, "[gpu] fatal error %d: %.*s\n", static_cast<int>(type), static_cast<int>(std::min<std::size_t>(bytes, 2048)), message.data ? message.data : "");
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
    static constexpr unsigned limit = 2, capture_limit = 1;
    std::array<WGPUSubmissionIndex, limit> fences{};
    unsigned size = 0, next = 0;
    std::atomic<std::uint64_t> waits{0};

    void admit(const char *route = "gpu", std::uint64_t frame = 0) {
        require_live_device();
        // A source-bound capture can allocate a full drawable readback.
        // Keep less overlapping work from attach until its exact capture(s)
        // retire. This is independent of the driver's swapchain image hint.
        const unsigned budget = g_present_capture.armed() ? capture_limit : limit;
        while (size >= budget) {
            const LiveStep step{LiveStep::fence, route, frame, 0, size};
            const unsigned oldest = (next + limit - size) % limit;
            // 'false' means other work is still queued, not that this
            // particular blocking wait failed.
            const bool empty = wgpuDevicePoll(g_device, true, &fences[oldest]);
            require_live_device();
            size = empty ? 0 : size - 1;
            waits.fetch_add(1, std::memory_order_relaxed);
        }
    }
    // Render owner only after a nonblocking CPU handoff check. Reserve one
    // credit for canonical work; a repeat never waits on an indexed fence.
    bool try_spare() {
        if (g_present_capture.armed()) return false;
        if (size >= limit-1) poll();
        return size < limit-1;
    }

    void submit(WGPUCommandBuffer cmd, const char *route = "gpu", std::uint64_t frame = 0, std::uint64_t commands = 0) {
        // Pinned wgpu-native aborts inside either submit API on queue-submit
        // errors. Do not try to catch/retry after commands may have run.
        const LiveStep step{LiveStep::queue, route, frame, commands, size};
        const auto fence = wgpuQueueSubmitForIndex(g_queue, 1, &cmd);
        require_live_device(); // a returned submit may have reported terminal loss via its callback
        fences[next] = fence;
        next = (next + 1) % limit;
        ++size;
    }
    void poll() {
        const bool empty = wgpuDevicePoll(g_device, false, nullptr);
        require_live_device();
        if (empty) size = 0;
    }
} g_live_submissions;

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

// The calls submit() makes after recording, in the same order (upload_data, the parameter records, finish, submit, the timestamps' map,
// the poll; then present()'s present and releases).
void run(Job &j) {
    const auto profile = j.readback_profile;
    rb::Scope job_time(profile, rb::post_job_ns);
    require_live_device();
    const auto from = std::chrono::steady_clock::now();
    const auto writes_from = rb::clock_ns(profile);
    if (j.blit) write_picture_uniform(j.blit_words, true);
    j.blit = false;
    if (j.writes) {
        upload_arena(j.arena,j.resident_transfers,[&](auto offset,auto *bytes,auto size){
            wgpuQueueWriteBuffer(g_queue,j.data,offset,bytes,size);
        });
        if (j.shape_words) wgpuQueueWriteBuffer(g_queue, j.data, j.arena.size() * 4, j.shapes.data(), j.shape_words * 4);
        wgpuQueueWriteBuffer(g_queue, j.params, 0, j.records.data(), j.records.size() * kParamStride);
    }
    rb::elapsed(profile, rb::post_writes_ns, writes_from);
    const auto finish_from = rb::clock_ns(profile);
    WGPUCommandBuffer cmd;
    {
        const LiveStep step{LiveStep::finish, j.trace_route, j.trace_frame, j.trace_commands, g_live_submissions.size};
        cmd = wgpuCommandEncoderFinish(j.enc, nullptr);
    }
    require_live_device();
    g_live_submissions.submit(cmd, j.trace_route, j.trace_frame, j.trace_commands);
    hse_submitted(j.hse_submission);
    j.hse_submission=0;
    rb::add(profile, rb::queue_submit);
    wgpuCommandBufferRelease(cmd);
    wgpuCommandEncoderRelease(j.enc);
    rb::elapsed(profile, rb::finish_submit_ns, finish_from);
    if (j.measure) {
        WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
        cb.mode = WGPUCallbackMode_AllowProcessEvents;
        cb.callback = query_mapped;
        wgpuBufferMapAsync(g_query_read, WGPUMapMode_Read, 0, 16, cb);
    }
    {
        rb::Scope polling(profile, rb::post_poll_ns);
        g_live_submissions.poll();
    }
    if (j.view) {
        require_live_device();
        WGPUStatus status;
        {
            const LiveStep step{LiveStep::present, j.trace_route, j.trace_frame, 0, g_live_submissions.size};
            status = wgpuSurfacePresent(g_surface);
        }
        require_presented(status, j.trace_route, j.present_frame);
        acknowledge_present(j.present_frame, true, j.window_receipts, j.source_viewport_matches);
        if (g_present_capture.pending()) g_present_capture.complete(g_device, true);
        wgpuTextureViewRelease(j.view);
        wgpuTextureRelease(j.texture);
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
    j.shapes.used = 0;
    j.shape_words = 0;
    j.records.clear();
    g_state->ns += static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - from).count());
    ++g_state->jobs;
}

#ifdef _WIN32
extern "C" __declspec(dllimport) void *__stdcall GetModuleHandleW(const wchar_t *name);
extern "C" __declspec(dllimport) void *__stdcall GetCurrentThread();
extern "C" __declspec(dllimport) void *__stdcall GetProcAddress(void *module, const char *name);
#endif
void loop() {
#ifdef _WIN32  // the name shows in profilers and speedcheck (SetThreadDescription, Windows 10 1607 on, looked up so older systems still start)
    using SetDescription = long(__stdcall *)(void *, const wchar_t *);
    if (void *kernel = GetModuleHandleW(L"kernel32.dll"))
        if (const auto set = reinterpret_cast<SetDescription>(GetProcAddress(kernel, "SetThreadDescription"))) set(GetCurrentThread(), L"ps2 submit");
#elif defined(__linux__)
    pthread_setname_np(pthread_self(), "ps2 submit");
#endif
    std::unique_lock<std::mutex> lock(g_state->mutex);
    for (;;) {
        g_state->cv.wait(lock, [] { return g_state->busy; });
        lock.unlock();
        run(g_state->job);
        lock.lock();
        g_state->busy = false;
        g_state->cv.notify_all();
    }
}

bool try_idle() {
    if (!g_state) return true;
    std::unique_lock lock(g_state->mutex,std::try_to_lock);
    return lock.owns_lock() && !g_state->busy;
}

void drain() {
    if (!g_state) return;
    std::unique_lock<std::mutex> lock(g_state->mutex);
    if (!g_state->busy) return;
    wt::Scope s(wt::kDrain);
    const tail_trace::Scope tail("worker-drain", tail_trace::source_frame, g_state->job.trace_frame, g_state->job.trace_commands);
    // Trace metadata is immutable until completion; do not read mutable
    // submission counters or handles from the waiting thread.
    const LiveStep step{LiveStep::drain, g_state->job.trace_route, g_state->job.trace_frame, g_state->job.trace_commands, 0};
    g_state->cv.wait(lock, [] { return !g_state->busy; });
}

// The job to fill: the last one is done, the thread exists.
Job &slot() {
    if (!g_state) {
        g_state = new State;
        std::thread(loop).detach();
        std::atexit([] { drain(); });  // the last picture is submitted before the library is torn down
    }
    drain();
    return g_state->job;
}

void go() {
    std::lock_guard<std::mutex> lock(g_state->mutex);
    g_state->busy = true;
    g_state->cv.notify_all();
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
    WGPUBindGroupEntry e[8] = {};
    WGPUBuffer buffers[8] = {g_vram, g_tables, params, data, g_clut, scratch ? scratch : g_scratch, g_cache, g_decoded};
    for (int i = 0; i < 8; ++i) {
        e[i] = WGPU_BIND_GROUP_ENTRY_INIT;
        e[i].binding = static_cast<std::uint32_t>(i);
        e[i].buffer = buffers[i];
        e[i].size = i == 2 ? kParamStride : WGPU_WHOLE_SIZE;
    }
    WGPUBindGroupDescriptor d = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    d.layout = g_layout;
    d.entryCount = 8;
    d.entries = e;
    return wgpuDeviceCreateBindGroup(g_device, &d);
}

void rebuild_group() {
    if (g_group) wgpuBindGroupRelease(g_group);
    g_group = make_group(g_params, g_data);
}

// The data buffer holds the arena and then the frame's shape records (g_shapes): the raster commands' parameter word 1 (where their records start)
// gets the arena's size added. Called once per submit, after the tile jobs are placed (they add to the arena).
void place_shapes() {
    const std::uint32_t base = static_cast<std::uint32_t>(g_arena.size());
    for (const std::uint32_t p : g_shape_params) g_param_records[p][1] += base;
    g_shape_params.clear();
}

// One write each: the arena, and the shape records right after it, from where draw() put them.
void upload_data() {
    upload_arena(g_arena,g_texture_resident.transfers,[](auto offset,auto *bytes,auto size){
        wt::write(g_queue,g_data,offset,bytes,size);
    });
    if (g_shapes.begin) wt::write(g_queue, g_data, g_arena.size() * 4, g_shapes.words.data(), g_shapes.begin * 4);
}

void ensure_capacity() {
    bool changed = false;
    const std::uint64_t data_bytes = std::max<std::uint64_t>((g_arena.size() + g_shapes.begin) * 4, 16);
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

void profile_submit(ReadbackCopy readback) {
    constexpr std::uint32_t kMax = 2048;
    if (!g_profile_queries) {
        WGPUQuerySetDescriptor qd = WGPU_QUERY_SET_DESCRIPTOR_INIT;
        qd.type = WGPUQueryType_Timestamp;
        qd.count = kMax * 2;
        g_profile_queries = wgpuDeviceCreateQuerySet(g_device, &qd);
        g_profile_resolve = make_buffer(kMax * 16, WGPUBufferUsage_QueryResolve | WGPUBufferUsage_CopySrc);
        g_profile_read = make_buffer(kMax * 16, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
    }
    ensure_capacity();
    upload_data();
    wt::write(g_queue, g_params, 0, g_param_records.data(), g_param_records.size() * kParamStride);
    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
    encode_resident_textures(enc);
    const std::uint32_t n = static_cast<std::uint32_t>(std::min<std::size_t>(g_commands.size(), kMax));
    for (std::uint32_t i = 0; i < g_commands.size(); ++i) {
        const Command &c = g_commands[i];
        WGPUPassTimestampWrites writes = WGPU_PASS_TIMESTAMP_WRITES_INIT;
        writes.querySet = g_profile_queries;
        writes.beginningOfPassWriteIndex = i * 2;
        writes.endOfPassWriteIndex = i * 2 + 1;
        WGPUComputePassDescriptor cd = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
        if (i < n) cd.timestampWrites = &writes;
        WGPUComputePassEncoder pass = wgpuCommandEncoderBeginComputePass(enc, &cd);
        wgpuComputePassEncoderSetPipeline(pass, pipeline_of(c));
        const std::uint32_t offset = c.param * kParamStride;
        wgpuComputePassEncoderSetBindGroup(pass, 0, g_group, 1, &offset);
        wgpuComputePassEncoderDispatchWorkgroups(pass, c.x, c.y, 1);
        wgpuComputePassEncoderEnd(pass);
        wgpuComputePassEncoderRelease(pass);
    }
    readback.encode(enc);
    if (n) {
        wgpuCommandEncoderResolveQuerySet(enc, g_profile_queries, 0, n * 2, g_profile_resolve, 0);
        wgpuCommandEncoderCopyBufferToBuffer(enc, g_profile_resolve, 0, g_profile_read, 0, n * 16);
    }
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
    require_live_device();
    g_live_submissions.submit(cmd);
    wgpuCommandBufferRelease(cmd);
    wgpuCommandEncoderRelease(enc);
    if (n) {
        bool done = false;
        WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
        cb.mode = WGPUCallbackMode_AllowProcessEvents;
        cb.callback = [](WGPUMapAsyncStatus, WGPUStringView, void *flag, void *) { *static_cast<bool *>(flag) = true; };
        cb.userdata1 = &done;
        wgpuBufferMapAsync(g_profile_read, WGPUMapMode_Read, 0, n * 16, cb);
        wait_until(done);
        const auto *t = static_cast<const std::uint64_t *>(wgpuBufferGetConstMappedRange(g_profile_read, 0, n * 16));
        std::size_t info = 0;
        for (std::uint32_t i = 0; t && i < n; ++i) {
            while (info < g_command_info.size() && g_command_info[info].index < i) ++info;
            std::fprintf(g_profile_out, "%llu %u %s %llu %u %u", static_cast<unsigned long long>(frame_count()), i, kEntryPoints[g_commands[i].pipeline],
                         static_cast<unsigned long long>(t[i * 2 + 1] > t[i * 2] ? t[i * 2 + 1] - t[i * 2] : 0), g_commands[i].x, g_commands[i].y);
            if (info < g_command_info.size() && g_command_info[info].index == i)
                for (std::uint32_t v : g_command_info[info].values) std::fprintf(g_profile_out, " %u", v);
            std::fprintf(g_profile_out, "\n");
        }
        wgpuBufferUnmap(g_profile_read);
    }
    g_commands.clear();
    g_command_info.clear();
    ++g_serial;
    g_param_records.clear();
    g_arena.clear();
    g_texture_resident.finish_submit();
    g_shapes.restart();
    g_decoded_used = 0;
    g_clut_loads = 0;
}

void bench_capture() {
    if(g_replay_verify && (g_bench.subs.size()>=1024 || !replay_reserve(
       g_param_records.size()*kParamStride+(g_arena.size()+g_shapes.begin)*4+g_commands.size()*sizeof(Command)))) {
        replay_refuse("capture-budget");g_bench_info.clear();return;
    }
    try {
    BenchSubmit &sub = g_bench.subs.emplace_back();
    sub.commands = g_commands;
    sub.params.resize(g_param_records.size() * (kParamStride / 4));
    if (!g_param_records.empty()) std::memcpy(sub.params.data(), g_param_records.data(), g_param_records.size() * kParamStride);
    sub.arena.assign(g_arena.data(), g_arena.data() + g_arena.size());
    sub.arena.insert(sub.arena.end(), g_shapes.words.data(), g_shapes.words.data() + g_shapes.begin);  // as the chip gets them (place_shapes)
    sub.info = std::move(g_bench_info);
    if(g_replay_verify)sub.cache_writes=std::move(g_replay_writes);
    if(g_midpoint_repeat_enabled&&g_picture.available&&!g_picture.pc_scene&&post::g_blit_pending&&
       !sub.commands.empty()&&sub.commands.back().pipeline==kDisplay)
        sub.scanout_frame=g_picture.frame;
    if(g_replay_verify&&at1_scene_provenance::enabled.load(std::memory_order_relaxed)){
        sub.scene_submission=g_serial;at1_scene_provenance::gpu_snapshot(g_serial,sub.scene);
        if(!replay_reserve(sub.scene.size()*sizeof(at1_scene_provenance::GpuReceipt))){g_bench_info.clear();return;}
    }
    g_bench_info.clear();
    } catch(const std::bad_alloc&) {
        if(!g_replay_verify)throw;
        replay_refuse("capture-allocation");g_bench_info.clear();
    }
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

void encode_picture(WGPUCommandEncoder enc, WGPUTextureView present_view) {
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
    const native_video::Rect rect{static_cast<int>((g_surface_width - post::g_blit[5]) / 2),
                                  static_cast<int>((g_surface_height - post::g_blit[6]) / 2),
                                  static_cast<int>(post::g_blit[5]), static_cast<int>(post::g_blit[6])};
    wgpuRenderPassEncoderSetViewport(rp, static_cast<float>(rect.x), static_cast<float>(rect.y),
                                    static_cast<float>(rect.width), static_cast<float>(rect.height), 0.0f, 1.0f);
    wgpuRenderPassEncoderSetPipeline(rp, g_blit);
    wgpuRenderPassEncoderSetBindGroup(rp, 0, g_use_owned_midpoint ? g_owned_midpoint.group :
        g_picture.texture_scene ? g_scene_texture.group : g_picture.pc_scene ? g_scene_group : g_blit_group, 0, nullptr);
    wgpuRenderPassEncoderDraw(rp, 3, 1, 0, 0);
    g_encoded_window_receipts = encode_window_ui(rp,{rect.x,rect.y,rect.width,rect.height});
    if(g_midpoint_repeat_enabled)g_midpoint_encoded_plain=!g_picture.pc_scene&&!g_overlay.on;
    if (g_overlay.on && g_overlay.group && g_surface_width && g_surface_height) {
        // the panel's own rectangle, cut to the window (a window made smaller than the panel shows its top left part)
        const std::uint32_t ox = std::min(g_overlay.x, g_surface_width - 1), oy = std::min(g_overlay.y, g_surface_height - 1);
        const std::uint32_t ow = std::min(g_overlay.width, g_surface_width - ox), oh = std::min(g_overlay.height, g_surface_height - oy);
        wgpuRenderPassEncoderSetViewport(rp, static_cast<float>(ox), static_cast<float>(oy), static_cast<float>(ow), static_cast<float>(oh), 0.0f, 1.0f);
        wgpuRenderPassEncoderSetPipeline(rp, g_overlay.pipeline);
        wgpuRenderPassEncoderSetBindGroup(rp, 0, g_overlay.group, 0, nullptr);
        wgpuRenderPassEncoderDraw(rp, 3, 1, 0, 0);
    }
    wgpuRenderPassEncoderEnd(rp);
    wgpuRenderPassEncoderRelease(rp);
    if (!g_use_owned_midpoint && g_present_capture.armed())
        g_present_capture.encode(g_device, enc, post::g_present_texture, g_picture.capture_frame, post::g_blit, g_video_limits.maxBufferSize);
}

bool can_post() {
    return post::enabled() && !ps2::hitch::on() && !g_bench.configured && !hw::g_memlog;
}

void fill_post_picture(post::Job &j, WGPUTextureView view, std::uint64_t frame) {
    if (view) j.view = view, j.texture = post::g_present_texture;
    j.present_frame = view ? frame : 0;
    j.window_receipts = g_encoded_window_receipts;
    j.source_viewport_matches = !view || g_picture.source_viewport_matches;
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
void submit_retained_picture(WGPUTextureView view, std::uint64_t frame) {
    // present_again() drained the last handoff and admitted this slot before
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
    encode_picture(enc, view);
    if (wt::g_on) ++wt::g_submits;
    ++g_submits;
    post::g_presented_async = async;
    if (async) {
        auto &j = post::slot();
        j.enc = enc;
        j.readback_profile = {};
        j.hse_submission = 0;
        j.trace_route = "retained-post";
        j.trace_frame = g_picture.frame;
        j.trace_commands = 0;
        j.measure = j.writes = false;
        j.blit = post_blit && post::g_blit_pending;
        if (j.blit) std::memcpy(j.blit_words, post::g_blit, sizeof post::g_blit), post::g_blit_pending = false;
        fill_post_picture(j, view, frame);
        post::go();
        return;
    }
    WGPUCommandBuffer cmd;
    {
        const LiveStep step{LiveStep::finish, "retained", g_picture.frame, 0, g_live_submissions.size};
        wt::Scope s(wt::kFinish);
        cmd = wgpuCommandEncoderFinish(enc, nullptr);
    }
    {
        wt::Scope s(wt::kSubmit);
        g_live_submissions.submit(cmd, "retained", g_picture.frame);
        wgpuCommandBufferRelease(cmd);
        wgpuCommandEncoderRelease(enc);
    }
    hw::memlog_tick(g_instance, g_queue, frame_count());
    {
        wt::Scope s(wt::kPoll);
        g_live_submissions.poll();
    }
}

// A direct-color draw does not read a palette. If the next load writes the
// same entries, it entirely supersedes that singleton's contribution, even
// if VRAM (or the requested source) changed in between. Inherit the older
// base, and leave the surviving read exactly where it was. The last slot is
// always produced; CPU palette/identity observers follow every guest load.
std::uint64_t g_clut_dispatches_covered = 0;
unsigned cover_direct_clut_loads() {
    if (g_clut_loads < 2 || !g_pre.empty() || !g_batch.prims.empty() ||
        g_bench.configured || g_profile_out || hse::raster_count ||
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

// Move only already-admitted direct-color raster commands. A physical CLUT
// load can stay between strips if it cannot read any delayed color write.
// Everything else (including a new production of the same CT16 address) is
// an ordered boundary, so the GPU view never samples a later surface version.
static unsigned replace_surface_strips() {
    if (!g_pc_scene || g_commands.empty() || !g_scale ||
        hw::kOwnedSpriteWidth*g_scale > g_video_limits.maxTextureDimension2D ||
        hw::kOwnedSpriteHeight*g_scale > g_video_limits.maxTextureDimension2D) return 0;
    const auto mode = wave_probe();
    if (mode == WaveProbe::reference || mode == WaveProbe::off) return 0;
    std::array<hw::SurfaceStrip,hw::kSurfaceStripLimit> strips;
    std::array<unsigned,hw::kSurfaceStripLimit> commands;
    unsigned count = 0, rasters = 0, replaced = 0, left = 0, top = 0, right = 0, bottom = 0;
    Range dst;
    const auto finish = [&] {
        // A single shared draw amortizes both ordered transfers. Short or
        // interrupted sections stay on their original route.
        if (rasters >= 8) {
            const auto *s = strips[0].setup;
            const std::array rect{left,top,right-left+1,bottom-top+1};
            const auto old = g_param_records.size();
            const auto p = push_params({s[1],s[2],s[3],rect[0],rect[1],rect[2],rect[3],0u}) * kParamStride;
            if (hw::owned_surface_strips({strips.data(),count},commands[0],commands[rasters-1]+1,p,rect)) {
                for (unsigned j=0;j<rasters;++j) g_commands[commands[j]].covered_strips = true;
                replaced += rasters;
                static unsigned log_budget = 512;
                if (mode == WaveProbe::audit && log_budget) {
                    --log_budget;
                    std::fprintf(stderr,"[at1-wave] ee=%llu submit=%llu commands=%u..%u src=%x/%u dst=%x z=%x tint=%08x strips=%u rect=%u,%u,%u,%u scale=%u\n",
                        static_cast<unsigned long long>(frame_count()),static_cast<unsigned long long>(g_serial),
                        commands[0],commands[rasters-1],s[12],s[13],s[1],s[5],strips[0].prim[13],count,
                        rect[0],rect[1],rect[2],rect[3],g_scale);
                }
            } else g_param_records.resize(old);
        }
        count = rasters = 0;
    };
    for (unsigned i=0;i<g_commands.size();++i) {
        if (count && (hw::surface_strip_barrier(i) ||
            std::any_of(g_ordered_rgb24.items.begin(),g_ordered_rgb24.items.begin()+g_ordered_rgb24.size,
                        [i](const auto &op) { return op.before==i; }))) finish();
        const auto &c = g_commands[i];
        if (c.covered_clut) continue; // the superseded load has no GPU readers
        if (!c.surface_strips) {
            bool ordered = false;
            if (count && c.pipeline==kLoadClut) {
                ordered = true;
                const auto &p = g_param_records[c.param];
                for (unsigned j=0;j<p[1] && ordered;++j) {
                    const auto *r = g_arena.data()+p[0]+j*12u;
                    const unsigned n = r[6] ? 256 : 16;
                    const auto read = r[4] ? pages(r[2],r[7],r[3],r[8]*16,r[9],r[8]*16+n-1,r[9]) :
                        pages(r[2],1,r[3],0,0,n==16 ? 7 : 15,n==16 ? 1 : 15);
                    ordered = read.hi <= kMemorySize && !dst.overlaps(read.lo,read.hi);
                }
            }
            if (!ordered) finish();
            continue;
        }
        const auto &p = g_param_records[c.param];
        const auto *prims = g_shapes.words.data()+p[1]-g_arena.size();
        const auto *setups = g_arena.data()+p[2];
        const auto *s = setups + prims[0]*kSetupWords;
        if (count && (count+c.surface_strips > strips.size() ||
            !std::equal(s+1,s+7,strips[0].setup+1) || !std::equal(s+12,s+16,strips[0].setup+12))) finish();

        const auto texture = pages(s[12],s[13],s[14],0,0,(1u<<(s[15]&255u))-1,(1u<<(s[15]>>8))-1);
        unsigned x0=hw::kOwnedSpriteWidth,y0=hw::kOwnedSpriteHeight,x1=0,y1=0;
        for (unsigned j=0;j<c.surface_strips;++j) {
            const auto *r = prims+j*kPrimWords;
            x0=std::min(x0,r[2]&65535u); y0=std::min(y0,r[2]>>16);
            x1=std::max(x1,r[3]&65535u); y1=std::max(y1,r[3]>>16);
        }
        const auto merge = [&] {
            if (count) {
                x0=std::min(x0,left); y0=std::min(y0,top);
                x1=std::max(x1,right); y1=std::max(y1,bottom);
            }
            dst=pages(s[1],s[2],s[3],x0,y0,x1,y1);
            const auto depth=pages(s[5],s[2],s[6],x0,y0,x1,y1);
            return dst.hi<=kMemorySize && depth.hi<=kMemorySize && texture.hi<=kMemorySize &&
                   !dst.overlaps(texture.lo,texture.hi) && !dst.overlaps(depth.lo,depth.hi);
        };
        if (!merge()) { finish(); continue; }
        left=x0; top=y0; right=x1; bottom=y1;
        commands[rasters++]=i;
        for (unsigned j=0;j<c.surface_strips;++j) {
            const auto *r = prims+j*kPrimWords;
            strips[count++]={r,setups+r[0]*kSetupWords};
        }
    }
    finish();
    return replaced;
}

static bool original_rgb24_pair_requested() {
    static const auto mode=os::env("PS2_AT1_TITLE_ORIGINAL");
    return mode=="1" || mode=="unclamped";
}

std::uint64_t g_native_rgb24_pairs{};
static unsigned replace_rgb24_pair() {
    // No command scan in ordinary frames. The E upload owner supplied these
    // indices, not an address heuristic or a readback of overwritten scratch.
    const auto &plan=g_rgb24_scratch_plan;
    if (plan.serial!=g_serial) return 0;
    // Only authenticated scratch uploads reach this diagnostic; ordinary
    // frames neither scan commands nor produce log lines.
    static const bool audit=os::env("AT1_RGB24_PAIR_AUDIT")=="1";
    struct PairAudit {
        const char *stage;
        unsigned uploads, commands, kick{};
        ~PairAudit() {
            static unsigned prints=0;
            if (stage && prints<64) {
                ++prints;
                std::fprintf(stderr,"[rgb24-pair-audit] frame=%llu uploads=%u commands=%u kick=%u stage=%s\n",
                    static_cast<unsigned long long>(frame_count()),uploads,commands,kick,stage);
            }
        }
    } note{audit?"upload-count":nullptr,plan.count,static_cast<unsigned>(g_commands.size())};
    if (plan.count!=plan.uploads.size()) return 0;
    if (audit) note.stage="painter-state";
    auto &painter=g_ordered_rgb24.painter;
    if (!g_pc_scene || !g_vram || g_scale!=1 || !painter.pair_pipelines_ready(g_device) || g_ordered_rgb24.size ||
        g_bench.configured || g_profile_out || hse::raster_count || !g_pre.empty() || !g_batch.prims.empty() ||
        at1_scene_provenance::enabled.load(std::memory_order_relaxed) || original_rgb24_pair_requested()) return 0;

    constexpr unsigned width=640, height=448, band=32, pixels=width*band;
    struct Candidate {
        hw::SceneColorTarget target{};
        std::array<hw::SceneRGB24Kick,28> kicks{};
        std::array<std::span<const std::uint8_t>,28> bands{};
        std::array<::at1::wgpu_scene::RGB24Coat,2> coats{};
        std::array<std::unique_ptr<Rgb24Compositor::Recording>,3> jobs;
        unsigned strips=14;
    } candidate;
    unsigned scratch=0;
    const auto arena=std::span(g_arena.data(),g_arena.size());
    for (unsigned i=0;i<plan.uploads.size();++i) {
        if (audit) { note.kick=i; note.stage="upload-position"; }
        const auto at=plan.uploads[i];
        if (at>=g_commands.size() || (i && at!=candidate.kicks[i-1].command+1)) return 0;
        const auto &upload=g_commands[at];
        if (upload.pipeline!=kUpload) return 0;
        const auto &p=g_param_records[upload.param];
        if (p[1]!=1 || p[2]!=pixels || p[0]>arena.size() || arena.size()-p[0]<12) return 0;
        const auto *u=arena.data()+p[0];
        if (!i) scratch=u[0];
        if (!scratch || (scratch&31u) || scratch+10*32>kMemorySize/256 ||
            u[0]!=scratch || u[1]!=10 || u[2]!=PSMCT24 || u[3] || u[4] || u[5]!=width ||
            u[6] || u[7]!=pixels || u[9] || (u[10]&0x7fffffffu)!=24 || u[11]) return 0;
        // cache_find/cache_insert pin these bytes to g_serial; arena bytes
        // have the same submit lifetime. Neither source can be read late.
        const std::span<const std::byte> bytes=u[10]>>31 ? std::as_bytes(std::span(g_cache_copy)) : std::as_bytes(arena);
        const auto offset=std::uint64_t(u[8])*4;
        if (offset>bytes.size() || bytes.size()-offset<3*pixels) return 0;
        candidate.bands[i]={reinterpret_cast<const std::uint8_t *>(bytes.data()+offset),3*pixels};

        unsigned raster=at+1;
        if (audit) note.stage="clut-raster";
        if (raster<g_commands.size() && g_commands[raster].pipeline==kLoadClut) {
            const auto &clut=g_param_records[g_commands[raster++].param];
            if (clut[1]!=1 || clut[0]>arena.size() || arena.size()-clut[0]<12) return 0;
            const auto *c=arena.data()+clut[0];
            // CBP=0 CSM1 CT32 (16 entries). Only the first band's two
            // writes can modify those source words; preserve both frontiers.
            if (c[2] || c[3]!=PSMCT32 || c[4] || c[5] || c[6]) return 0;
        }
        if (raster>=g_commands.size()) return 0;
        const auto &command=g_commands[raster];
        const bool mixed_tail=i+1==plan.uploads.size() && command.primitives==2;
        if (command.pipeline!=kRaster || (!mixed_tail && command.primitives!=1) || command.mip || command.covered_strips ||
            command.native_effect || command.bank_clear || command.surface_strips) return 0;
        const auto &r=g_param_records[command.param];
        if (r[5]!=r[6] || r[9]!=~0u || r[10]!=~0u || r[1]<arena.size() ||
            r[1]-arena.size()>g_shapes.begin || g_shapes.begin-(r[1]-arena.size())<kPrimWords ||
            r[2]>arena.size() || arena.size()-r[2]<kSetupWords) return 0;
        const auto *shape=g_shapes.words.data()+r[1]-arena.size();
        const auto *s=arena.data()+r[2];
        const auto y=i/2*band;
        if (audit) note.stage="sprite";
        if (shape[0] || (shape[1]&~hw::kSceneStaticTexture)!=(1u|hw::kSceneStaticSprite) ||
            shape[2]!=(y<<16) || shape[3]!=((y+band-1u)<<16|639u) ||
            u2f(shape[4])!=0.f || u2f(shape[5])!=float(y) || u2f(shape[6])!=640.f || u2f(shape[7])!=32.f ||
            u2f(shape[15])!=8.f || u2f(shape[16])!=8.f || u2f(shape[18])!=10248.f || u2f(shape[19])!=520.f) return 0;
        constexpr unsigned flags=2u|8u|16u|32u|512u|2048u|8192u; // TME, ABE, FST, masked ALWAYS Z, clamp, TCC
        if (audit) note.stage="material";
        if ((s[0]&~256u)!=flags || (s[1]!=0 && s[1]!=140*32) || s[2]!=10 || s[3]!=PSMCT24 || (s[4]&0xffffffu) ||
            s[7]!=((0x44u<<12)|(1u<<8)) || s[9]!=128 || s[10]!=(639u<<16) || s[11]!=(447u<<16) ||
            s[12]!=scratch || s[13]!=10 || s[14]!=PSMCT24 || s[15]!=(10u|5u<<8) || s[18] || s[19] || (s[20]&255u)!=128) return 0;
        const auto tint=shape[13];
        if (!(i%2) && tint!=0x80808080u) return 0;
        if (!i) candidate.target={s[1],s[2],s[3]};
        if (candidate.target.bp!=s[1]) return 0;
        auto &coat=candidate.coats[i%2];
        if (i<2) coat={tint,0x80000044u,0x30000u,s[4],128,false,true,false};
        else if (coat.rgba!=tint || coat.mask!=s[4]) return 0;
        const auto dst=pages(s[1],s[2],s[3],0,0,width-1,height-1);
        if (dst.overlaps(scratch*256u,(scratch+320u)*256u)) return 0;
        if (mixed_tail) {
            if (g_shapes.begin-(r[1]-arena.size())<2*kPrimWords) return 0;
            const auto *next=shape+kPrimWords;
            const auto setup=std::uint64_t(r[2])+std::uint64_t(next[0])*kSetupWords;
            if (setup>arena.size() || arena.size()-setup<kSetupWords || (next[1]&kKindMask)!=1) return 0;
            const auto *fade=arena.data()+setup;
            if (fade[0]&2u || !std::equal(s+1,s+4,fade+1)) return 0;
            // The standalone fade remains in its original packed/PC batch
            // with the last current. Keep the corresponding old there too.
            candidate.strips=13;
        }
        candidate.kicks[i]={raster,tint,s};
    }
    const auto cut=std::span(candidate.kicks).first(2*candidate.strips);
    if (audit) note.stage="pc-owner";
    if (!hw::scene_replace_rgb24_pair(candidate.target,cut,&candidate,[](void *self,hw::SceneAttachment scene)
            -> std::shared_ptr<const void> {
        auto &p=*static_cast<Candidate *>(self);
        auto &painter=g_ordered_rgb24.painter;
        const auto source=painter.prepare_source_bands(p.bands,width,height);
        const auto map=source ? g_ordered_rgb24.band_map(p.target,width,height) : nullptr;
        if (!map) return {};
        p.jobs[0]=painter.prepare(*source,p.coats,g_vram,map,0,band,1);
        p.jobs[1]=painter.prepare(*source,p.coats,g_vram,map,0,band,2);
        p.jobs[2]=painter.prepare(*source,p.coats,g_vram,map,band,(p.strips-1)*band,3);
        if (!p.jobs[0] || !p.jobs[1] || !p.jobs[2]) return {};
        const bool wide=scene.x_scale==.75f;
        auto color=painter.prepare_scene(*source,p.coats,scene.color,{scene.width,scene.height,wide ? scene.width : 0u,
            0,(wide ? 7u : 8u)*scene.width,8u*scene.height},p.strips);
        if (!color || !painter.scene_ready(*color,scene.color)) return {};
        return std::shared_ptr(std::move(color));
    },[](WGPUCommandEncoder enc,std::span<const void *const> work) noexcept {
        for (const auto *w:work) {
            const auto &scene=*static_cast<const Rgb24Compositor::SceneRecording *>(w);
            if (!Rgb24Compositor::record_committed_scene(enc,scene)) std::abort();
            ++g_native_rgb24_pairs;
        }
    })) return 0;
    // Commit packed jobs at the original hazard frontiers (including right
    // before a later same-index PC reader), only after PC tape admission.
    g_ordered_rgb24.items[0]={candidate.kicks[0].command,std::move(candidate.jobs[0])};
    g_ordered_rgb24.items[1]={candidate.kicks[1].command,std::move(candidate.jobs[1])};
    g_ordered_rgb24.items[2]={cut.back().command,std::move(candidate.jobs[2])};
    g_ordered_rgb24.size=3;
    for (const auto &kick:cut) g_commands[kick.command].covered_strips=true;
    if (audit) note.stage="recorded";
    return cut.size();
}

void submit(WGPUTextureView present_view, std::uint64_t present_frame, ReadbackCopy readback) {
    const GifWork::Scope sample(GifWork::submit);
    const auto profile = readback.source ? rb::render_token() : rb::Token{};
    require_live_device();
    if (g_commands.empty() && !present_view && !readback.source && !g_dense_classic_to_seal && !g_fmv_seal.group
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
    { // Finish current CPU records while the previous encoder may still be
        // finishing/presenting. Mode 1 owns its swapped CPU payload; mode 2
        // already uploaded it. Shared GPU resources stay behind drain().
        const GifWork::Scope sample(GifWork::tiles);
        finish_tiles(true);
    }
    place_shapes();
    {
        const GifWork::Scope sample(GifWork::drain);
        rb::Scope draining(profile, rb::submit_drain_ns);
        post::drain(); // reuse shared GPU command and surface state only after handoff
    }
    { // before cache/arena writes, encoder creation, or post handoff
        const GifWork::Scope sample(GifWork::fence);
        g_live_submissions.admit("source", trace_frame);
    }
    page_cache_admit(); // owner admission, before profile diversion or post handoff
    cache_flush_writes();
    const auto prepare_hse = [](bool profile_only) {
        return hse::raster_count && hse::raster_prepare(g_serial,g_commands,g_param_records,
            {g_arena.data(),g_arena.size()},{g_shapes.words.data(),g_shapes.begin},g_shapes.size(),
            [](const Command &c){return c.pipeline==kRaster;},profile_only);
    };
    if(at1_scene_provenance::enabled.load(std::memory_order_relaxed))
        at1_scene_provenance::gpu_capture(g_serial,g_commands,g_param_records,
            std::span<const std::uint32_t>(g_arena.data(),g_arena.size()),
            std::span<const std::uint32_t>(g_shapes.words.data(),g_shapes.begin),
            [](const Command &c){return c.pipeline==kRaster;});
    if (g_bench.capturing) bench_capture();
    if (!present_view) post::g_blit_pending = false; // the sealed tuple lives in g_picture, not in the GPU uniform
    if (g_profile_out && !present_view && g_timestamps && frame_count() >= g_profile_from && frame_count() < g_profile_to) {
        prepare_hse(true);
        rb::add(profile, rb::profile_route);
        profile_submit(readback);
        return;
    }
    const auto covered_rgb24 = replace_rgb24_pair();
    const auto covered_cluts = cover_direct_clut_loads();
    const auto covered_strips = replace_surface_strips()+covered_rgb24;
    bool card_work;
    {
        const GifWork::Scope detail(GifWork::buffer);
        ensure_capacity();
        card_work = hw::scene_pending();
        if (card_work) hw::scene_prepare(g_data, [](std::uint32_t index) {
            // Cross an ordinary canonical dispatch only at the exact index
            // of a mirror certified by the scene owner. Replaced commands and
            // aliased snapshots can have their own native side effects.
            if (index >= g_commands.size()) return hw::SceneCommand::barrier;
            const auto &cmd = g_commands[index];
            if (cmd.pipeline == kLoadClut) return hw::SceneCommand::palette;
            if (cmd.pipeline != kRaster || cmd.covered_strips || cmd.mip || cmd.native_effect || cmd.bank_clear) return hw::SceneCommand::barrier;
            const auto &p = g_param_records[cmd.param];
            return p[5]==p[6] ? hw::SceneCommand::raster : hw::SceneCommand::frozen_raster;
        }, g_param_records);
    }
    if (ps2::hitch::on()) {
        for (const Command &c : g_commands) {
            if (c.covered_clut || c.covered_strips) continue;
            if (!c.bank_clear.only_draw) {
                ++g_hitch_now.commands[c.pipeline];
                g_hitch_now.groups[c.pipeline] += static_cast<std::uint64_t>(c.x) * c.y;
            }
            if (gif_work) gif_work->clut_dispatches += c.pipeline == kLoadClut;
        }
        g_hitch_now.arena_bytes += (g_arena.size() + g_shapes.begin) * 4;
        ++g_hitch_now.submits;
        if (gif_work) {
            gif_work->arena_bytes += (g_arena.size()+g_shapes.begin)*4;
            gif_work->commands += g_commands.size() - covered_cluts - covered_strips;
        }
    }
    if (tail_trace::includes(trace_frame) && g_commands.size() >= 128) {
        std::array<unsigned,kPipelines> records{}, dispatched{};
        unsigned native_dense=0, eligible_strips=0, batched_strips=0, decode_requests=0, bank_clears=0;
        for (const auto &c : g_commands) {
            ++records[c.pipeline];
            if (!c.covered_clut && !c.covered_strips && !c.bank_clear.only_draw) ++dispatched[c.pipeline];
            bank_clears += bool(c.bank_clear);
            native_dense += bool(c.native_effect);
            eligible_strips += c.surface_strips != 0;
            batched_strips += c.covered_strips;
            if (c.pipeline == kDecode) decode_requests += std::max(1u, g_param_records[c.param][3]);
        }
        std::fprintf(stderr,"[at1-tail-work] source=%llu serial=%llu raw=%zu raster=%u/%u clut=%u/%u decode=%u/%u upload=%u/%u dense=%u strip_eligible=%u strip_covered=%u pc_scene=%u decode_requests=%u bank_clears=%u\n",
            static_cast<unsigned long long>(trace_frame),static_cast<unsigned long long>(g_serial),g_commands.size(),
            dispatched[kRaster],records[kRaster],dispatched[kLoadClut],records[kLoadClut],dispatched[kDecode],records[kDecode],
            dispatched[kUpload],records[kUpload],native_dense,eligible_strips,batched_strips, unsigned(card_work),decode_requests,bank_clears);
    }
    // the submit thread takes the writes, finish, submit and present (post above); a present only with its surface texture (present())
    const bool async = can_post() && (!present_view || post::g_present_texture);
    rb::add(profile, rb::submit_posted, async ? 1 : 0);
    post::g_presented_async = false;
    const bool post_writes = async && post::mode() == 1;
    const bool post_blit = post::g_blit_pending && post_writes && present_view;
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
    const bool bank_work = std::any_of(g_commands.begin(),g_commands.end(),[](const Command &c) { return bool(c.bank_clear); });
    const bool measure = g_timestamps && !g_query_pending && !card_work && !bank_work &&
        std::none_of(g_commands.begin(),g_commands.end(),[](const Command &cmd) { return bool(cmd.native_effect); });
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
    WGPUPassTimestampWrites writes = WGPU_PASS_TIMESTAMP_WRITES_INIT;
    writes.querySet = g_queries;
    writes.beginningOfPassWriteIndex = 0;
    writes.endOfPassWriteIndex = 1;
    WGPUComputePassDescriptor cd = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
    if (measure) cd.timestampWrites = &writes;
    WGPUComputePassEncoder pass = nullptr;
    const auto open_gs_pass = [&] {
        wt::Scope s(wt::kBeginPass);
        pass = wgpuCommandEncoderBeginComputePass(enc, &cd);
    };
    // A mixed source can start with a native render pass or contain covered
    // compute commands. Open the GS pass only when there is a real dispatch;
    // timestamped pure-GS submits keep their original begin/end scope.
    if (!card_work && !bank_work) open_gs_pass();
    Pipeline current = kPipelines;
    bool current_mip = false;
    DenseEffectTarget *unpublished = nullptr;
    DenseEffectTarget *bound_dense = nullptr;
    WGPUBindGroup dense_bind = nullptr;
    const auto publish_dense = [&] {
        if (!unpublished) return;
        if (!unpublished->texture) { unpublished=nullptr; return; }
        if (pass) {
            wgpuComputePassEncoderEnd(pass);
            wgpuComputePassEncoderRelease(pass);
            pass = nullptr;
            current = kPipelines;
        }
        WGPUTexelCopyBufferInfo from = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
        from.buffer = unpublished->pixels;
        from.layout.bytesPerRow = unpublished->pitch*4u;
        from.layout.rowsPerImage = unpublished->height;
        WGPUTexelCopyTextureInfo to = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
        to.texture = unpublished->texture;
        const WGPUExtent3D extent{unpublished->width,unpublished->height,1};
        wgpuCommandEncoderCopyBufferToTexture(enc,&from,&to,&extent);
        unpublished = nullptr;
    };
    ++g_submits;
    ++g_total_passes;
    const auto hse_submission=prepare_hse(false)?g_serial:0;
    std::uint32_t command_index = 0;
    std::size_t next_rgb24 = 0;
    const auto record_rgb24 = [&] {
        if (next_rgb24 == g_ordered_rgb24.size || g_ordered_rgb24.items[next_rgb24].before != command_index) return;
        publish_dense();
        if (!pass) open_gs_pass();
        g_ordered_rgb24.encode(pass,command_index,next_rgb24);
        current=kPipelines; // the next original dispatch must restore its bindings
    };
    for (const Command &c : g_commands) {
        if (card_work && hw::scene_before(command_index)) {  // the card's work that goes before this command (the order of the command stream)
            publish_dense();
            pass = hw::scene_encode(enc, command_index, pass, g_group);  // may go on in this compute pass or end it
            current = kPipelines;
        }
        record_rgb24();
        ++command_index;
        if (c.covered_clut || c.covered_strips) continue; // still service native operations at this index
        if (!c.bank_clear.only_draw) ++g_dispatches[c.pipeline];
        if (c.bank_clear) {
            if (pass) {
                wgpuComputePassEncoderEnd(pass);
                wgpuComputePassEncoderRelease(pass);
                pass = nullptr;
            }
            current = kPipelines;
            const std::uint32_t samples = g_scale*g_scale;
            wgpuCommandEncoderClearBuffer(enc,g_vram,std::uint64_t(c.bank_clear.begin)*samples,
                                          std::uint64_t(c.bank_clear.bytes)*samples);
            ++g_native_bank_clears;
            g_native_bank_raster_omitted += c.bank_clear.only_draw;
        }
        const std::uint32_t offset = c.param * kParamStride;
        if (!c.bank_clear.only_draw) {
            if (!pass) open_gs_pass();
            if (c.pipeline != current || c.mip != current_mip) {
                wt::Scope s(wt::kSetPipeline);
                wgpuComputePassEncoderSetPipeline(pass, pipeline_of(c));
                current = c.pipeline;
                current_mip = c.mip;
            }
            {
                wt::Scope s(wt::kSetGroup);
                wgpuComputePassEncoderSetBindGroup(pass, 0, g_group, 1, &offset);
            }
            wt::Scope s(wt::kDispatch);
            wgpuComputePassEncoderDispatchWorkgroups(pass, c.x, c.y, 1);
        }
        if (auto *dense = c.native_effect.get()) {
            // Dispatches stay ordered with atlas uploads and palette loads;
            // publish a dense image only at a possible native read boundary.
            if (unpublished && unpublished!=dense) publish_dense();
            if (c.native_zero_clear) {
                if (pass) {
                    wgpuComputePassEncoderEnd(pass);
                    wgpuComputePassEncoderRelease(pass);
                    pass=nullptr;
                }
                wgpuCommandEncoderClearBuffer(enc,dense->pixels,0,std::uint64_t(dense->pitch)*dense->height*4u);
            }
            if (!pass) open_gs_pass();
            if (bound_dense!=dense) {
                if (dense_bind) wgpuBindGroupRelease(dense_bind);
                dense_bind = make_group(g_params,g_data,dense->pixels);
                bound_dense = dense;
            }
            wgpuComputePassEncoderSetPipeline(pass,g_raster_native);
            wgpuComputePassEncoderSetBindGroup(pass,0,dense_bind,1,&offset);
            wgpuComputePassEncoderDispatchWorkgroups(pass,c.x,c.y,1);
            unpublished = dense;
            current = kPipelines;
        }
    }
    publish_dense();
    if (card_work) pass = hw::scene_encode(enc, ~0u, pass, g_group);
#ifdef AT1_NATIVE_MODEL_SHADOW
    if (card_work && g_picture.pc_scene && g_picture.frame && hw::model_motion_enabled()) {
        auto suffix=hw::take_scene_authored_suffix(g_picture.frame,g_picture.author_layout);
        if (suffix.picture) {
            if (tail_trace::includes(suffix.picture))
                std::fprintf(stderr,"[at1-author-suffix] picture=%llu bank=%llu groups=%zu first=%llu last=%llu coverage=partial\n",
                    (unsigned long long)suffix.picture,(unsigned long long)suffix.bank,suffix.count,
                    (unsigned long long)suffix.first_submit,(unsigned long long)suffix.last_submit);
            g_picture.author_suffix=std::move(suffix);
        }
    }
#endif
    record_rgb24();
    if (next_rgb24 != g_ordered_rgb24.size) {
        std::fputs("[gpu] committed native RGB24 work missed its command frontier\n",stderr);
        std::abort();
    }
    g_ordered_rgb24.size=0;
    if (dense_bind) wgpuBindGroupRelease(dense_bind);
    g_dense_effect_reads.clear();
    if (pass) {
        wt::Scope s(wt::kEndPass);
        wgpuComputePassEncoderEnd(pass);
        wgpuComputePassEncoderRelease(pass);
    }
    if (auto sealed=std::exchange(g_dense_classic_to_seal,{}); sealed && g_scene_pixels)
        wgpuCommandEncoderCopyBufferToBuffer(enc,sealed->pixels,0,g_scene_pixels,0,
            std::uint64_t(sealed->pitch)*sealed->height*4u);
    if (g_fmv_seal.group) fmv_scene_encode(enc);
    readback.encode(enc);
    if (measure) {
        wgpuCommandEncoderResolveQuerySet(enc, g_queries, 0, 2, g_query_resolve, 0);
        wgpuCommandEncoderCopyBufferToBuffer(enc, g_query_resolve, 0, g_query_read, 0, 16);
    }
    g_encoded_window_receipts = {};
    if (present_view) encode_picture(enc, present_view);
    if (tail_encode_from != tail_trace::Clock::time_point{})
        tail_trace::event("host-encode",trace_frame,g_commands.size(),card_work,tail_encode_from,tail_trace::Clock::now());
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
        j.hse_submission=hse_submission;
        j.readback_profile = rb::post_token(profile);
        j.measure = measure;
        j.data = g_data;
        j.params = g_params;
        fill_post_picture(j, present_view, present_frame);
        j.writes = post_writes;
        j.blit = post_blit;
        if (post_blit) std::memcpy(j.blit_words, post::g_blit, sizeof post::g_blit), post::g_blit_pending = false;
        if (post_writes) {
        if (wt::g_on) wt::g_bytes += (g_arena.size() + g_shapes.begin) * 4 - resident_skipped +
            g_param_records.size() * kParamStride;
        // the frame's words go with the job and the drawing thread goes on with the job's emptied ones from last time
        std::swap(j.arena, g_arena);
        j.resident_transfers.swap(g_texture_resident.transfers);
        std::swap(j.records, g_param_records);
        j.shape_words = g_shapes.begin;
        if (g_shapes.begin) {
            const std::size_t open = g_shapes.size();  // the open batch's records stay here, at the front (as Shapes::restart)
            std::swap(j.shapes, g_shapes.words);
            g_shapes.words.used = 0;
            if (open) g_shapes.words.append(j.shapes.data() + j.shape_words, open);
            g_shapes.begin = 0;
        }
        }
        if (measure) g_query_pending = true;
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
        g_live_submissions.submit(cmd, "source", trace_frame, g_commands.size());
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
    {
        const GifWork::Scope detail(GifWork::poll);
        wt::Scope s(wt::kPoll);
        g_live_submissions.poll();
    }
    }
    g_commands.clear();
    g_command_info.clear();
    ++g_serial;
    g_param_records.clear();
    g_arena.clear();
    g_texture_resident.finish_submit();
    g_shapes.restart();
    g_decoded_used = 0;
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

bool read_back(WGPUBuffer source, std::uint64_t bytes, void *out, std::uint64_t offset = 0, bool pending_commands = false, rb::Token profile = {}, std::uint64_t *copy_revision = nullptr) {
    { rb::Scope draining(profile, rb::gpu_drain_before_ns); post::drain(); }
    const bool diagnose = readback_log_enabled();
    const auto started = diagnose ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    if (pending_commands) {
        { rb::Scope submitting(profile, rb::gpu_submit_ns); submit(nullptr, 0, {source, g_readback, offset, bytes}); }
        { rb::Scope draining(profile, rb::gpu_drain_after_ns); post::drain(); } // still precedes MapAsync
    } else {
        g_live_submissions.admit();
        WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
        wgpuCommandEncoderCopyBufferToBuffer(enc, source, offset, g_readback, 0, bytes);
        WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
        require_live_device();
        page_cache_admit();
        g_live_submissions.submit(cmd);
        wgpuCommandBufferRelease(cmd);
        wgpuCommandEncoderRelease(enc);
    }
    if (copy_revision) *copy_revision = g_download_page.revision; // before any map/pump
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

// Verifier bindings may exceed ordinary VRAM staging capacity. Keep the live
// download buffer and all ordinary download behavior unchanged.
bool read_replay_buffer(WGPUBuffer source,std::uint64_t bytes,void*out){
    if(!source||!g_readback)return false;
    return bounded_readback::copy(wgpuBufferGetSize(source),wgpuBufferGetSize(g_readback),bytes,out,
        [&](std::uint64_t offset,std::uint64_t count,void*destination){
            return read_back(source,count,destination,offset);
        });
}

bool wait_gpu() {
    post::drain();
    struct Result { bool done=false,success=false; } result;
    WGPUQueueWorkDoneCallbackInfo cb = WGPU_QUEUE_WORK_DONE_CALLBACK_INFO_INIT;
    cb.mode = WGPUCallbackMode_AllowProcessEvents;
    cb.callback = [](WGPUQueueWorkDoneStatus status, WGPUStringView, void *flag, void *) {
        auto &r=*static_cast<Result *>(flag);r.success=status==WGPUQueueWorkDoneStatus_Success;r.done=true;
    };
    cb.userdata1 = &result;
    wgpuQueueOnSubmittedWorkDone(g_queue, cb);
    wait_until(result.done);
    return result.success;
}

void bench_start() {
    if(g_replay_verify) {
        g_replay_refusal=nullptr;g_replay_first_frame_end=0;g_replay_capture_bytes=0;g_replay_writes.clear();g_bench.subs.clear();g_bench_info.clear();
        if(g_mode!=Mode::primary||g_hd.enabled()||g_profile_out) {
            std::fprintf(stderr,"[gpu-replay] refused unsupported HW/HD/profile/backend; original presentation retained\n");g_bench.done=true;return;
        }
        try { g_replay=std::make_unique<isolated_replay::Resources>(); }
        catch(const std::bad_alloc&){g_bench.done=true;std::fprintf(stderr,"[gpu-replay] refused allocation\n");return;}
        const std::array<WGPUBuffer,8> sources{g_vram,g_tables,nullptr,nullptr,g_clut,g_scratch,g_cache,g_decoded};
        if(!g_replay->begin(g_device,g_queue,g_layout,sources)) {
            std::fprintf(stderr,"[gpu-replay] refused resource bounds/allocation; original presentation retained\n");g_replay.reset();g_bench.done=true;return;
        }
        g_replay_sources=sources;g_replay_device=g_device;g_replay_scale=g_scale;
        g_bench.capturing=true;
        std::fprintf(stderr,"[gpu-replay] capturing owned compute commands; no animation interpolation\n");return;
    }
    post::drain();
    g_live_submissions.admit();
    const std::uint64_t bytes = static_cast<std::uint64_t>(kMemorySize) * g_scale * g_scale;
    g_bench.vram_copy = make_buffer(bytes, WGPUBufferUsage_CopyDst | WGPUBufferUsage_CopySrc);
    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
    wgpuCommandEncoderCopyBufferToBuffer(enc, g_vram, 0, g_bench.vram_copy, 0, bytes);
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
    require_live_device();
    page_cache_admit();
    g_live_submissions.submit(cmd);
    wgpuCommandBufferRelease(cmd);
    wgpuCommandEncoderRelease(enc);
    g_bench.capturing = true;
    g_bench.subs.clear();
    g_bench_info.clear();
    std::fprintf(stderr, "[bench] capturing the chip work of vblank %llu (game frame %llu)\n", static_cast<unsigned long long>(g_bench.vblank),
                 static_cast<unsigned long long>(frame_count()));
}

struct BenchBuffers {
    WGPUBuffer params = nullptr, data = nullptr;
    WGPUBindGroup group = nullptr;
};

// Per submit and command: 1 for a drawing run of sprites only that spans a good part of the screen (the glow, blur and copy passes of lane glow), else 0.
std::vector<std::vector<char>> g_bench_glow;

// Encodes `reps` copies of the frame (restore memory, then every captured submit as one compute pass) minus the kinds of work in `skip`, submits them all at once and
// returns the milliseconds per copy.
double bench_time(const std::vector<BenchBuffers> &bufs, unsigned skip, unsigned reps, bool restore, int size_filter = 0) {
    const std::uint64_t bytes = static_cast<std::uint64_t>(kMemorySize) * g_scale * g_scale;
    std::vector<WGPUCommandBuffer> cmds;
    for (unsigned r = 0; r < reps; ++r) {
        WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
        if (restore) wgpuCommandEncoderCopyBufferToBuffer(enc, g_bench.vram_copy, 0, g_vram, 0, bytes);
        for (std::size_t i = 0; i < g_bench.subs.size(); ++i) {
            WGPUComputePassEncoder pass = wgpuCommandEncoderBeginComputePass(enc, nullptr);
            Pipeline current = kPipelines;
            bool current_mip = false;
            for (std::size_t n = 0; n < g_bench.subs[i].commands.size(); ++n) {
                const Command &c = g_bench.subs[i].commands[n];
                if (skip & (1u << c.pipeline)) continue;
                if (size_filter && size_filter <= 2 && c.pipeline == kRaster && ((c.x * c.y <= 8u) == (size_filter == 1))) continue;  // 1: leave out the small runs (8 tiles or fewer), 2: leave out the big ones
                if (size_filter >= 3 && c.pipeline == kRaster && (g_bench_glow[i][n] != 0) == (size_filter == 3)) continue;  // 3: leave out the full-screen sprite passes (lane glow), 4: leave out all the others
                if (c.pipeline != current || c.mip != current_mip) {
                    wgpuComputePassEncoderSetPipeline(pass, pipeline_of(c));
                    current = c.pipeline;
                    current_mip = c.mip;
                }
                const std::uint32_t offset = c.param * kParamStride;
                wgpuComputePassEncoderSetBindGroup(pass, 0, bufs[i].group, 1, &offset);
                wgpuComputePassEncoderDispatchWorkgroups(pass, c.x, c.y, 1);
            }
            wgpuComputePassEncoderEnd(pass);
            wgpuComputePassEncoderRelease(pass);
        }
        cmds.push_back(wgpuCommandEncoderFinish(enc, nullptr));
        wgpuCommandEncoderRelease(enc);
    }
    wait_gpu();
    const auto t0 = std::chrono::steady_clock::now();
    require_live_device();
    page_cache_admit();
    wgpuQueueSubmit(g_queue, cmds.size(), cmds.data());
    wait_gpu();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    for (WGPUCommandBuffer c : cmds) wgpuCommandBufferRelease(c);
    return ms / reps;
}

// `count` copies of one command, alone in a pass, in one submit: milliseconds for the lot.
double bench_one(const BenchBuffers &buf, const Command &c, unsigned count) {
    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
    WGPUComputePassEncoder pass = wgpuCommandEncoderBeginComputePass(enc, nullptr);
    wgpuComputePassEncoderSetPipeline(pass, pipeline_of(c));
    const std::uint32_t offset = c.param * kParamStride;
    for (unsigned i = 0; i < count; ++i) {
        wgpuComputePassEncoderSetBindGroup(pass, 0, buf.group, 1, &offset);
        wgpuComputePassEncoderDispatchWorkgroups(pass, c.x, c.y, 1);
    }
    wgpuComputePassEncoderEnd(pass);
    wgpuComputePassEncoderRelease(pass);
    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
    wgpuCommandEncoderRelease(enc);
    wait_gpu();
    const auto t0 = std::chrono::steady_clock::now();
    require_live_device();
    page_cache_admit();
    wgpuQueueSubmit(g_queue, 1, &cmd);
    wait_gpu();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    wgpuCommandBufferRelease(cmd);
    return ms;
}

std::uint64_t fnv_hash(const std::vector<std::uint32_t> &words, std::size_t first, std::size_t count) {
    std::uint64_t h = 1469598103934665603ull;
    for (std::size_t i = first; i < first + count && i < words.size(); ++i) {
        h ^= words[i];
        h *= 1099511628211ull;
    }
    return h;
}



std::uint64_t bytes_of_vram() { return static_cast<std::uint64_t>(kMemorySize) * g_scale * g_scale; }

// Bounded image of the authenticated sprite's private compute target, not
// the window image. Samples use the production CT32/CT24 swizzle and retain
// original raster order, including later draws in the same captured VBlank.
struct MidpointPreview {
    unsigned x{},y{},width{},height{},scale{},bp{},bw{};
    std::vector<std::uint8_t> original,midpoint;
};
bool read_midpoint_preview(MidpointPreview &preview,const at1_scene_provenance::GpuReceipt &r,
                           const isolated_replay::SpritePatch &patch,WGPUBuffer source,
                           std::vector<std::uint8_t> &rgb) {
    constexpr unsigned max_side=384, max_coord=2047, margin=8;
    constexpr std::uint64_t max_readback=32u<<20;
    const auto bp=r.setup[1],bw=r.setup[2],psm=r.setup[3];
    if(!source||g_scale<1||g_scale>6||bp>=0x4000u||!bw||bw>63||psm>1)return false;
    std::uint32_t fmt[5];
    fmt_words(psm,bp,bw,fmt);
    if(!std::equal(std::begin(fmt),std::end(fmt),r.setup.begin()+30))return false;
    const unsigned x0=std::min(r.shape[2]&65535u,patch.words[2]&65535u);
    const unsigned y0=std::min(r.shape[2]>>16,patch.words[2]>>16);
    const unsigned x1=std::max(r.shape[3]&65535u,patch.words[3]&65535u);
    const unsigned y1=std::max(r.shape[3]>>16,patch.words[3]>>16);
    if(x0>x1||y0>y1||x1>max_coord||y1>max_coord||x1>=bw*64)return false;
    preview.x=x0>margin?x0-margin:0;
    preview.y=y0>margin?y0-margin:0;
    preview.width=std::min({max_coord,bw*64-1,x1+margin})-preview.x+1;
    preview.height=std::min(max_coord,y1+margin)-preview.y+1;
    if(preview.width>max_side||preview.height>max_side)return false;
    preview.scale=g_scale;preview.bp=bp;preview.bw=bw;

    const auto offset=[&](unsigned x,unsigned y){
        // Select one raster-center sample when multiple logical subpixels are
        // stored. The image never purports to show the presentation upscaler.
        const auto k=(g_scale/2)*(g_scale+1);
        return std::uint64_t(gs::address32(bp,bw,x,y))*g_scale*g_scale+k*4;
    };
    std::uint64_t first=~std::uint64_t{},last=0;
    for(unsigned y=preview.y;y<preview.y+preview.height;++y)
        for(unsigned x=preview.x;x<preview.x+preview.width;++x){
            const auto at=offset(x,y);first=std::min(first,at);last=std::max(last,at+4);
        }
    if(last>std::uint64_t(wgpuBufferGetSize(source))||last-first>max_readback)return false;
    std::vector<std::uint32_t> words((last-first)/4);
    if(!read_back(source,last-first,words.data(),first))return false;
    // Do not return partially copied rows on readback refusal.
    rgb.resize(std::size_t(preview.width)*preview.height*3);
    std::size_t i=0;
    for(unsigned y=preview.y;y<preview.y+preview.height;++y)
        for(unsigned x=preview.x;x<preview.x+preview.width;++x){
            const auto value=words[(offset(x,y)-first)/4];
            for(unsigned shift:{0,8,16})rgb[i++]=std::uint8_t(value>>shift);
        }
    return true;
}
bool write_midpoint_preview(const std::string &path,const MidpointPreview &preview,
                            std::uint64_t before,std::uint64_t after) {
    const auto stride=std::size_t(preview.width)*3;
    if(!stride||!preview.height||preview.original.size()!=stride*preview.height||
       preview.midpoint.size()!=preview.original.size()||preview.midpoint==preview.original)return false;
    auto *file=os::open(path,"wbx");
    if(!file)return false;
    bool ok=std::fprintf(file,"P6\n# isolated compute crop: left=original right=midpoint; source=%llu->%llu x=%u y=%u scale=%u bp=%u bw=%u\n%u %u\n255\n",
        (unsigned long long)before,(unsigned long long)after,preview.x,preview.y,preview.scale,preview.bp,preview.bw,
        preview.width*2,preview.height)>0;
    for(std::size_t i=0;ok&&i<preview.original.size();i+=stride){
        ok=std::fwrite(preview.original.data()+i,1,stride,file)==stride&&
           std::fwrite(preview.midpoint.data()+i,1,stride,file)==stride;
    }
    ok=std::fclose(file)==0&&ok;
    if(!ok){std::error_code error;std::filesystem::remove(os::path(path),error);}
    return ok;
}

constexpr unsigned kReplayScratchBinding = 5;

struct MidpointScanout {
    std::uint64_t frame{},serial_floor{};
    std::uint64_t offset{},bytes{};
    unsigned width{},height{};
    std::vector<std::uint32_t> baseline,pending;
    bool verified{};
};

// Display's admitted zero-origin progressive path maps sample (x,y) to GS
// (x/scale,y/scale), exactly the inclusive packed bounds tested by raster().
// Check the union of the two rectangles, not their enclosing rectangle.
bool scanout_delta_owned(std::span<const std::uint32_t> a,std::span<const std::uint32_t> b,
                         unsigned width,unsigned height,
                         const auto &shape_a,const auto &shape_b) {
    const auto covers=[](const auto &shape,unsigned x,unsigned y) {
        return x>=(shape[2]&65535u)&&x<=(shape[3]&65535u)&&y>=(shape[2]>>16)&&y<=(shape[3]>>16);
    };
    bool changed=false;
    for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x) {
        const auto at=std::size_t(y)*width+x;
        if(a[at]==b[at])continue;
        if(!covers(shape_a,x/g_scale,y/g_scale)&&!covers(shape_b,x/g_scale,y/g_scale))return false;
        changed=true;
    }
    return changed;
}

bool midpoint_source_current(std::uint64_t frame,std::uint64_t serial_floor) {
    if(!g_midpoint_repeat_enabled||!g_scheduled_presentation||!g_surface||!g_picture.available||
       g_picture.pc_scene||!g_picture.source_viewport_matches||!frame||frame==~std::uint64_t{}||g_picture.frame!=frame+1||
       g_midpoint_source_ack.load()!=frame||g_pending_present_frame.load()!=frame+1||
       g_present_inflight.load()||!serial_floor||
       serial_floor!=at1_scene_provenance::minimum_serial.load()||g_overlay.on||g_present_capture.armed())return false;
    const auto layers=g_window_pictures.shown(at1::window_ui::display());
    return !layers[0]&&!layers[1];
}
bool begin_midpoint_scanout(MidpointScanout &out,std::span<const BenchSubmit> prefix,
                            std::size_t target,const at1_scene_provenance::GpuReceipt &sprite,
                            const at1_scene_capture::Pair &endpoints,
                            const BenchSubmit &right,const at1_scene_provenance::GpuReceipt &right_sprite,
                            const BenchSubmit &pending) {
    // The EE advances its clock, then enqueues kPresent, then kVblank.
    // A draw observed on source N reaches the display token for N+1.
    const auto frame=endpoints.before.source_frame+1, floor=endpoints.before.serial_floor;
    if(!midpoint_source_current(frame,floor)||prefix.empty()||target>=prefix.size())return false;
    const auto &tail=prefix.back();
    if(tail.scanout_frame!=frame||tail.commands.empty())return false;
    const auto &display=tail.commands.back();
    const auto param=std::uint64_t(display.param)*64;
    if(display.pipeline!=kDisplay||param>tail.params.size()||tail.params.size()-param<64)return false;
    if(target+1==prefix.size()&&sprite.source.command>=tail.commands.size()-1)return false;
    const auto *p=tail.params.data()+param;
    if(pending.scanout_frame!=frame+1||pending.commands.empty())return false;
    const auto &next_display=pending.commands.back();
    const auto next_param=std::uint64_t(next_display.param)*64;
    if(next_display.pipeline!=kDisplay||next_param>pending.params.size()||
       pending.params.size()-next_param<64)return false;
    isolated_replay::SpritePatch unchanged;
    if((&right==&pending&&right_sprite.source.command>=pending.commands.size()-1)||
       !isolated_replay::make_sprite_patch(right,right_sprite,0,0,g_scale,g_tile,kRaster,unchanged))return false;
    const auto *next=pending.params.data()+next_param;
    if(next[7]||next[9]||next[3]||next[4]||next[5]!=p[5]||next[6]!=p[6]||
       next[0]!=right_sprite.setup[1]||next[1]!=right_sprite.setup[2]||next[2]!=right_sprite.setup[3]||
       next[8]!=g_picture.blit[2]||next[8]==p[8]||
       (next[8]!=field_base(0)&&next[8]!=field_base(1)))return false;
    const std::uint64_t width=std::uint64_t(p[5])*g_scale,height=std::uint64_t(p[6])*g_scale;
    if(!width||!height||width!=g_picture.blit[0]||height!=g_picture.blit[1]||
       p[7]||p[9]||p[3]||p[4]||g_picture.blit[4]||p[8]!=g_picture.blit[3]||
       (p[8]!=field_base(0)&&p[8]!=field_base(1))||
       p[0]!=sprite.setup[1]||p[1]!=sprite.setup[2]||p[2]!=sprite.setup[3]||p[2]>1||
       width*height>g_field_words||width*height>(16u<<20)/4||
       display.x!=(width+7)/8||display.y!=(height+7)/8||
       next_display.x!=display.x||next_display.y!=display.y)return false;
    const auto lookup=[](const Command &c){return pipeline_of(c);};
    if(!g_replay->run(prefix,lookup)||!wait_gpu()||!midpoint_source_current(frame,floor))return false;
    const auto offset=std::uint64_t(p[8])*4, bytes=width*height*4;
    std::vector<std::uint32_t> original(bytes/4), latest(bytes/4);
    if(!read_back(g_replay->working(kReplayScratchBinding),bytes,original.data(),offset)||
       !read_back(g_scratch,bytes,latest.data(),offset)||original!=latest||
       !read_back(g_scratch,bytes,latest.data(),std::uint64_t(next[8])*4)||
       !scanout_delta_owned(original,latest,unsigned(width),unsigned(height),sprite.shape,right_sprite.shape))return false;
    out={frame,floor,offset,bytes,unsigned(width),unsigned(height),std::move(original),std::move(latest),{}};
    return true;
}
void finish_midpoint_scanout(MidpointScanout &out,const auto &before,const auto &after,const auto &sample) {
    if(!midpoint_source_current(out.frame,out.serial_floor))return;
    std::vector<std::uint32_t> midpoint(out.bytes/4);
    out.verified=read_back(g_replay->working(kReplayScratchBinding),out.bytes,midpoint.data(),out.offset)&&
       scanout_delta_owned(out.baseline,midpoint,out.width,out.height,before,sample)&&
       scanout_delta_owned(out.pending,midpoint,out.width,out.height,after,sample);
}
void arm_midpoint_repeat(const MidpointScanout &field) {
    if(!field.verified||!midpoint_source_current(field.frame,field.serial_floor)||!g_blit_layout)return;
    const auto pixels=g_replay->working(kReplayScratchBinding);
    const auto alignment=g_video_limits.minStorageBufferOffsetAlignment;
    if(!pixels||!alignment||field.offset%alignment)return;
    const auto size=wgpuBufferGetSize(pixels);
    if(field.offset>size||field.bytes>size-field.offset)return;
    // Bind only the validated field, rebased to zero in the shader. The
    // verifier drops the replay writer before the render owner can repeat.
    if(const auto group=make_blit_group(pixels,field.offset,field.bytes)){
        retire_owned_midpoint();
        g_owned_midpoint={group,field.frame,field.serial_floor,g_surface_width,g_surface_height};
        std::fprintf(stderr,"[gpu-motion] verified private progressive scanout armed before pending source\n");
    }
}

// Diagnostic only: source endpoints are copied under the EE observation lock.
// Never read guest memory or borrow a current actor pointer on this thread.
// Replay through the earlier completed render VBlank, not merely through the
// moving actor: later foreground commands must still occlude the sampled sprite.
// This is an isolated compute replay, not permission to display the result.
bool verify_owned_motion_prefix(const at1_scene_capture::Pair &endpoints,MidpointPreview *preview=nullptr,MidpointScanout *scanout=nullptr) {
    if(scanout)*scanout={};
    const auto frame_end=g_replay_first_frame_end;
    if(!frame_end||frame_end>=g_bench.subs.size())return false;
    unsigned examined=0;
    std::size_t target=frame_end,right_index=0;
    isolated_replay::SpritePatch patch;
    const at1_scene_provenance::GpuReceipt *receipt=nullptr,*right_receipt=nullptr;
    for(std::size_t i=0;i<frame_end;++i) {
        const auto &sub=g_bench.subs[i];
        for(const auto &a:sub.scene) {
            if(a.source.identity.transaction!=endpoints.before.transaction||
               a.source.identity.source_frame!=endpoints.before.source_frame)continue;
            for(std::size_t j=frame_end;j<g_bench.subs.size();++j) {
                const auto &later=g_bench.subs[j];
                for(const auto &b:later.scene) {
                    if(++examined>256)return false; // bounded opt-in work
                    if(b.submission!=later.scene_submission)continue;
                    const auto candidate=isolated_replay::sprite_motion_candidate(endpoints.before,a,endpoints.after,b,0.5f);
                    if(!candidate||(!candidate->dx&&!candidate->dy))continue;
                    isolated_replay::SpritePatch next;
                    if(!isolated_replay::make_sprite_patch(sub,a,candidate->dx,candidate->dy,
                            g_scale,g_tile,kRaster,next))continue;
                    if(target!=frame_end)return false; // this experiment only owns one sprite
                    target=i;patch=next;receipt=&a;right_index=j;right_receipt=&b;
                }
            }
        }
    }
    if(target==frame_end||!at1_scene_capture::consecutive(endpoints.before,endpoints.after))return false;
    const std::span<const BenchSubmit> prefix(g_bench.subs.data(),frame_end);
    const auto lookup=[](const Command &c){return pipeline_of(c);};
    const bool complete_scanout=scanout&&begin_midpoint_scanout(*scanout,prefix,target,*receipt,endpoints,
        g_bench.subs[right_index],*right_receipt,g_bench.subs.back());
    const bool captured=preview&&(complete_scanout||(g_replay->run(prefix,lookup)&&wait_gpu()))&&
        read_midpoint_preview(*preview,*receipt,patch,g_replay->working(0),preview->original);
    if(!at1_scene_capture::consecutive(endpoints.before,endpoints.after))return false;
    const bool ran=g_replay->run(prefix,lookup,patch.words,patch.offset,target)&&wait_gpu()&&
        at1_scene_capture::consecutive(endpoints.before,endpoints.after);
    if(complete_scanout&&ran)finish_midpoint_scanout(*scanout,receipt->shape,right_receipt->shape,patch.words);
    if(captured&&ran)
        read_midpoint_preview(*preview,*receipt,patch,g_replay->working(0),preview->midpoint);
    std::fprintf(stderr,"[gpu-motion] owned midpoint VBlank %s; source=%llu->%llu; presentation-disabled\n",
        ran?"RERASTERED":"REFUSED",(unsigned long long)endpoints.before.source_frame,
        (unsigned long long)endpoints.after.source_frame);
    return ran;
}

void verify_isolated_replay_impl() {
    g_bench.capturing=false;g_bench.done=true;
    // Snapshot before queue waits/readbacks while the EE may advance independently.
    std::unique_ptr<at1_scene_capture::Pair> endpoints;
    if(at1_scene_capture::enabled.load(std::memory_order_relaxed)) {
        endpoints=std::make_unique<at1_scene_capture::Pair>();
        if(!at1_scene_capture::latest_pair(*endpoints))endpoints.reset();
    }
    if(g_replay_refusal||!g_replay||!g_replay->ready()) {
        std::fprintf(stderr,"[gpu-replay] refused %s; original presentation retained\n",g_replay_refusal?g_replay_refusal:"missing-initial-state");
        g_replay.reset();g_bench.subs.clear();return;
    }
    if(!wait_gpu()) {
        std::fprintf(stderr,"[gpu-replay] refused failed original queue completion; original presentation retained\n");return;
    }
    // post::drain inside wait_gpu orders worker submission before this fence.
    // Only captured submissions are marked; success is not pixel correctness.
    for(auto &sub:g_bench.subs) {
        at1_scene_provenance::gpu_completed(sub.scene_submission);
        at1_scene_provenance::gpu_snapshot(sub.scene_submission,sub.scene);
    }
    const std::array<WGPUBuffer,8> live{g_vram,g_tables,nullptr,nullptr,g_clut,g_scratch,g_cache,g_decoded};
    if(live!=g_replay_sources||g_device!=g_replay_device||g_scale!=g_replay_scale||
       g_mode!=Mode::primary||g_hd.enabled()||g_profile_out) {
        std::fprintf(stderr,"[gpu-replay] refused resource lifecycle/backend change\n");return;
    }
    for(unsigned i=0;i<8;++i)if(i!=2&&i!=3)
        if(!live[i]||wgpuBufferGetSize(live[i])!=g_replay->bytes(i)) {
            std::fprintf(stderr,"[gpu-replay] refused resource size change\n");return;
        }
    std::array<std::vector<std::uint32_t>,8> expected;
    bool ok=true;
    for(unsigned i=0;i<8&&ok;++i)if(i!=2&&i!=3){
        expected[i].resize(g_replay->bytes(i)/4);
        ok=read_replay_buffer(live[i],g_replay->bytes(i),expected[i].data());
    }
    const auto lookup=[](const Command &c){return pipeline_of(c);};
    if(ok)ok=g_replay->run(g_bench.subs,lookup);
    if(ok)ok=wait_gpu();
    unsigned mismatched=0,mutated=0;
    for(unsigned i=0;i<8&&ok;++i)if(i!=2&&i!=3){
        std::vector<std::uint32_t> output(expected[i].size()),unchanged(expected[i].size());
        ok=read_replay_buffer(g_replay->working(i),g_replay->bytes(i),output.data())&&read_replay_buffer(live[i],g_replay->bytes(i),unchanged.data());
        if(!ok)break; // a failed read may have written only a prefix
        if(output!=expected[i])mismatched|=1u<<i;
        if(unchanged!=expected[i])mutated|=1u<<i;
    }
    std::fprintf(stderr,"[gpu-replay] fixed-command reraster %s; mismatch-bindings=0x%x live-mutated=0x%x; NOT animation interpolation\n",ok&&!mismatched&&!mutated?"MATCH":"NOT VERIFIED",mismatched,mutated);
    if(ok&&!mismatched&&!mutated&&at1_scene_capture::enabled.load(std::memory_order_relaxed)) {
        const auto output=os::env("PS2_GPU_MIDPOINT_OUTPUT");
        MidpointPreview preview;
        MidpointScanout scanout;
        const bool motion=endpoints&&verify_owned_motion_prefix(*endpoints,output.empty()?nullptr:&preview,g_midpoint_repeat_enabled?&scanout:nullptr);
        // Independently re-check every live binding after the private reraster.
        unsigned motion_mutated=0;
        for(unsigned i=0;i<8;++i)if(i!=2&&i!=3) {
            std::vector<std::uint32_t> unchanged(expected[i].size());
            if(!read_replay_buffer(live[i],g_replay->bytes(i),unchanged.data())||unchanged!=expected[i])motion_mutated|=1u<<i;
        }
        if(motion&&!motion_mutated)arm_midpoint_repeat(scanout);
        if(g_midpoint_repeat_enabled&&!g_owned_midpoint.group)
            std::fprintf(stderr,"[gpu-motion] window repeat refused: no verified retained progressive source\n");
        if(!output.empty()){
            const bool saved=motion&&!motion_mutated&&at1_scene_capture::consecutive(endpoints->before,endpoints->after)&&
                write_midpoint_preview(output,preview,endpoints->before.source_frame,endpoints->after.source_frame);
            std::fprintf(stderr,"[gpu-motion] private midpoint image: %s; never presented\n",saved?"saved":"refused (no qualified visible crop, unsupported readback, or file unavailable)");
        }
        std::fprintf(stderr,"[gpu-motion] source-pair=%s live-mutated=0x%x; no display authorization\n",
            motion?"RERASTERED":"UNQUALIFIED",motion_mutated);
    }
    g_replay.reset();g_replay_writes.clear();g_bench.subs.clear();
}

void verify_isolated_replay() {
    try {verify_isolated_replay_impl();}
    catch(const std::bad_alloc&) {std::fprintf(stderr,"[gpu-replay] refused allocation; original presentation retained\n");}
    g_replay.reset();g_replay_writes.clear();g_bench.subs.clear();g_replay_sources={};g_replay_device=nullptr;
}

void bench_run() {
    if(g_replay_verify){verify_isolated_replay();return;}
    g_bench.capturing = false;
    g_bench.done = true;
    if (g_bench.subs.empty()) {
        std::fprintf(stderr, "[bench] no chip work in that frame\n");

        return;
    }
    wait_gpu();
    std::vector<BenchBuffers> bufs;
    std::size_t total_commands = 0;
    std::uint64_t kind_count[kPipelines] = {};
    for (const BenchSubmit &sub : g_bench.subs) {
        BenchBuffers b;
        b.params = make_buffer(std::max<std::uint64_t>(sub.params.size() * 4, kParamStride), WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
        b.data = make_buffer(std::max<std::uint64_t>(sub.arena.size() * 4, 16), WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
        if (!sub.params.empty()) wgpuQueueWriteBuffer(g_queue, b.params, 0, sub.params.data(), sub.params.size() * 4);
        if (!sub.arena.empty()) wgpuQueueWriteBuffer(g_queue, b.data, 0, sub.arena.data(), sub.arena.size() * 4);
        b.group = make_group(b.params, b.data);
        bufs.push_back(b);
        total_commands += sub.commands.size();
        for (const Command &c : sub.commands) ++kind_count[c.pipeline];
    }
    wait_gpu();

    std::fprintf(stderr, "[bench] %zu submits, %zu commands:", g_bench.subs.size(), total_commands);
    for (int k = 0; k < kPipelines; ++k) std::fprintf(stderr, " %s %llu", kEntryPoints[k], static_cast<unsigned long long>(kind_count[k]));
    std::fprintf(stderr, "\n");
    const unsigned reps = static_cast<unsigned>(g_bench.reps);
    const unsigned all = (1u << kPipelines) - 1;
    struct Variant {
        const char *name;
        unsigned skip;
        bool restore;
        int size_filter = 0;
    };
    g_bench_glow.assign(g_bench.subs.size(), {});
    for (std::size_t i = 0; i < g_bench.subs.size(); ++i) {
        g_bench_glow[i].assign(g_bench.subs[i].commands.size(), 0);
        for (const BenchInfo &b : g_bench.subs[i].info)
            if (b.index < g_bench_glow[i].size() && b.prims && b.kinds[1] == b.prims && b.tiles >= 400) g_bench_glow[i][b.index] = 1;
    }
    const Variant variants[] = {{"restore only", all, true},
                                {"everything", 0, true},
                                {"without raster", 1u << kRaster, true},
                                {"without decode", 1u << kDecode, true},
                                {"without snapshot", 1u << kSnapshot, true},
                                {"without decode and snapshot", (1u << kDecode) | (1u << kSnapshot), true},
                                {"without raster and snapshot", (1u << kRaster) | (1u << kSnapshot), true},
                                {"raster only", all & ~(1u << kRaster), true},
                                {"snapshot only", all & ~(1u << kSnapshot), true},
                                {"decode only", all & ~(1u << kDecode), true},
                                {"upload and clut only", all & ~((1u << kUpload) | (1u << kLoadClut)), true},
                                {"upload only", all & ~(1u << kUpload), true},
                                {"clut only", all & ~(1u << kLoadClut), true},
                                {"copy and display only", all & ~((1u << kCopyRead) | (1u << kCopyWrite) | (1u << kDisplay)), true},
                                {"raster, big runs only (over 8 tiles)", all & ~(1u << kRaster), true, 1},
                                {"raster, small runs only (8 tiles or fewer)", all & ~(1u << kRaster), true, 2},
                                {"everything but the sprite-only runs", 0, true, 3},
                                {"everything but the sprite-only runs, raster only", all & ~(1u << kRaster), true, 3},
                                {"raster, sprite-only runs (glow) only", all & ~(1u << kRaster), true, 4}};
    bench_time(bufs, 0, 3, true);  // warm up
    for (const Variant &v : variants) {
        double best = 1e30;
        for (int trial = 0; trial < 3; ++trial) best = std::min(best, bench_time(bufs, v.skip, reps, v.restore, v.size_filter));
        std::fprintf(stderr, "[bench] %-32s %8.3f ms per frame\n", v.name, best);
    }
    // what one dispatch costs when it does next to nothing: 64 words copied by a snapshot
    {
        BenchBuffers micro;
        micro.params = make_buffer(kParamStride, WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
        micro.data = make_buffer(16, WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
        const std::uint32_t record[kParamStride / 4] = {0, 64};
        wgpuQueueWriteBuffer(g_queue, micro.params, 0, record, sizeof record);
        micro.group = make_group(micro.params, micro.data);
        const Command tiny{kSnapshot, 1, 1, 0};
        double best = 1e30;
        for (int trial = 0; trial < 5; ++trial) best = std::min(best, bench_one(micro, tiny, 400));
        std::fprintf(stderr, "[bench] tiny dispatch: %.2f us each (400 in a row)\n", best * 1000.0 / 400.0);
        const double one = bench_one(micro, tiny, 1);
        std::fprintf(stderr, "[bench] submit and wait for one tiny dispatch: %.0f us\n", one * 1000.0);
        // per drawing run: the same run 8 times in a row, minus the same number of tiny dispatches
        const unsigned count = 8;
        double base = 1e30;
        for (int trial = 0; trial < 5; ++trial) base = std::min(base, bench_one(micro, tiny, count));
        if (os::env("PS2_GPU_BENCH_DETAIL") != "0")
            for (std::size_t i = 0; i < g_bench.subs.size(); ++i) {
                std::size_t info = 0;
                for (std::size_t n = 0; n < g_bench.subs[i].commands.size(); ++n) {
                    const Command &c = g_bench.subs[i].commands[n];
                    if (c.pipeline != kRaster && c.pipeline != kSnapshot) continue;
                    double t = 1e30;
                    for (int trial = 0; trial < 3; ++trial) t = std::min(t, bench_one(bufs[i], c, count));
                    const double us = std::max(0.0, t - base) * 1000.0 / count;
                    if (c.pipeline == kSnapshot) {
                        std::fprintf(stderr, "[bench-run] %zu.%zu snapshot groups %u us %.1f\n", i, n, c.x * c.y, us);
                        continue;
                    }
                    while (info < g_bench.subs[i].info.size() && g_bench.subs[i].info[info].index < n) ++info;
                    if (info >= g_bench.subs[i].info.size() || g_bench.subs[i].info[info].index != n) continue;
                    const BenchInfo &b = g_bench.subs[i].info[info];
                    std::fprintf(stderr,
                                 "[bench-run] %zu.%zu raster us %.1f tiles %u prims %u entries %u snapshot %u tri %u sprite %u line %u point %u tex %u blend %u ztest %u zwrite %u atest %u bilinear %u fog %u date %u fpsm %u tpsm %u setups %u area %.0f bbox %.0f\n",
                                 i, n, us, b.tiles, b.prims, b.entries, b.snapshot, b.kinds[0], b.kinds[1], b.kinds[2], b.kinds[3], b.textured, b.blended, b.ztest, b.zwrite,
                                 b.atest, b.bilinear, b.fog, b.date, b.fpsm, b.tpsm, b.setups, b.area, b.bbox);
                }
            }
        wgpuBindGroupRelease(micro.group);
        wgpuBufferRelease(micro.params);
        wgpuBufferRelease(micro.data);
    }
    // the memory after one more copy of the frame: a fingerprint to compare builds (and the whole memory in a file if asked for)
    bench_time(bufs, 0, 1, true);
    std::vector<std::uint32_t> vram(static_cast<std::size_t>(kMemorySize / 4) * g_scale * g_scale);
    read_back(g_vram, vram.size() * 4, vram.data());
    std::fprintf(stderr, "[bench] memory after the frame: hash %016llx\n", static_cast<unsigned long long>(fnv_hash(vram, 0, vram.size())));
    if (const std::string path = os::env("PS2_GPU_BENCH_DUMP"); !path.empty()) {
        if (std::FILE *f = os::open(path.c_str(), "wb")) {
            std::fwrite(vram.data(), 4, vram.size(), f);
            std::fclose(f);
        }
    }

    for (BenchBuffers &b : bufs) {
        wgpuBindGroupRelease(b.group);
        wgpuBufferRelease(b.params);
        wgpuBufferRelease(b.data);
    }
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

// The shader's picture of a memory format: base address, pages per row, swizzle table, packed layout bits, pixel mask (what fmt_of in gs.wgsl used to compute per tile pass).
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

std::uint32_t make_setup(const State &st, std::uint64_t attr, std::uint32_t *w) {
    const Context &c = st.ctx[(attr >> 9) & 1u];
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
    w[10] = (static_cast<std::uint32_t>(c.scissor) & 0x7FFu) | ((static_cast<std::uint32_t>(c.scissor >> 16) & 0x7FFu) << 16);
    w[11] = (static_cast<std::uint32_t>(c.scissor >> 32) & 0x7FFu) | ((static_cast<std::uint32_t>(c.scissor >> 48) & 0x7FFu) << 16);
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
std::uint32_t make_mip(const State &st, std::uint64_t attr, std::uint32_t *m) {
    std::fill(m, m + kMipWords, 0u);
    static const bool off = std::getenv("PS2_MIPMAP") && std::getenv("PS2_MIPMAP")[0] == '0';  // PS2_MIPMAP=0: level 0 and MMAG's filter, as before (an A/B aid)
    if (!(attr & 0x10u) || off) return 0;
    const Context &c = st.ctx[(attr >> 9) & 1u];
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

// One try at starting a graphics API: an instance, an optional surface, an adapter and a device. On failure everything made is released again and false comes
// back, so the next API can be tried. A software adapter (Direct3D's WARP) is only taken when software_ok: a real graphics chip on
// another API is better.
static bool open_backend([[maybe_unused]] std::uint32_t backends, const char *name, bool software_ok, [[maybe_unused]] const std::string &dxc_dll, const SurfaceTarget *target = nullptr) {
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
    options.forceFallbackAdapter = std::getenv("PS2_GPU_FALLBACK") != nullptr;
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
        const char *api = info.backendType == WGPUBackendType_Vulkan ? "Vulkan" : info.backendType == WGPUBackendType_D3D12 ? "Direct3D 12" : info.backendType == WGPUBackendType_Metal ? "Metal" : "other";
        g_shader_backend = info.backendType == WGPUBackendType_Vulkan ? "vulkan" : selected_dx12 ? "dx12" : info.backendType == WGPUBackendType_Metal ? "metal" : "other";
        const bool software = info.adapterType == WGPUAdapterType_CPU;
        if (software && !software_ok)
            std::fprintf(stderr, "[gpu] %s has only a software adapter (%.*s): looking for a real graphics chip on another API first\n", name, static_cast<int>(info.device.length), info.device.data);
        else
            std::fprintf(stderr, "[gpu] %.*s (%.*s) on %s%s\n", static_cast<int>(info.device.length), info.device.data, static_cast<int>(info.description.length), info.description.data, api, software ? " (software adapter)" : "");
        wgpuAdapterInfoFreeMembers(info);
        if (software && !software_ok) return give_up();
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
    bool forced = false;
    const std::string requested_backend = os::env("PS2_GPU_BACKEND");
    forced = !requested_backend.empty();
    if (!backend_order(requested_backend, windows, order)) {
        std::fprintf(stderr, "[gpu] invalid PS2_GPU_BACKEND=%s: expected vulkan, dx12 or d3d12; refusing implicit backend\n", requested_backend.c_str());
        return false;
    }
    // First round: real graphics chips only; second round (when there is more than one API to try): software adapters too.
    const BackendTry *chosen = nullptr;
    std::string dxc, precompiled;
    bool dxc_checked = false;
    for (int round = 0; round < 2 && !chosen; ++round) {
        for (const BackendTry &t : order) {
            const bool dx12 = (t.backends & WGPUInstanceBackend_DX12) != 0;
            // Do not inspect/load a Windows HLSL compiler on a working Vulkan route.
            if (dx12 && !dxc_checked) {
                dxc = find_dxc();
                precompiled = qualified_dxc(dxc);
                dxc_checked = true;
            }
            // DXC where Direct3D 12 may run; if that cannot start with it, the same API is tried again with FXC before the next API.
            const bool software_ok = std::getenv("PS2_GPU_FALLBACK") || (!forced && (round == 1 || order.size() == 1));
            bool opened = dx12 && !precompiled.empty() && open_backend(t.backends, t.name, software_ok, precompiled, target);
            if (opened) std::fprintf(stderr, "[gpu] DX12 startup uses the private precompiled DXIL helper\n");
            if (!opened && dx12 && !dxc.empty())
                opened = open_backend(t.backends, t.name, software_ok, dxc, target);
            if (!opened) {
                if (dx12 && !dxc.empty()) std::fprintf(stderr, "[gpu] Direct3D 12 could not start with DXC: trying FXC\n");
                opened = open_backend(t.backends, t.name, software_ok, std::string(), target);
            }
            if (opened) {
                chosen = &t;
                break;
            }
        }
        if (order.size() == 1) break;
    }
    if (!chosen) {
        if (forced) {
            std::fprintf(stderr, "[gpu] requested PS2_GPU_BACKEND=%s is unavailable; refusing another API or software GS\n", order[0].name);
        }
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

static void draw_atlas_cell_u(const State &, const Vertex *, int, atlas_dma::Cell);
// Kept only for the independently invoked offscreen legacy-side comparison.
[[maybe_unused]] static void draw_qmap_apron(const State &, std::span<const atlas_dma::SideQuad>);

static bool prepare_rgb24_band_pipelines(bool startup) {
    auto &painter=g_ordered_rgb24.painter;
    if (painter.band_pipelines_ready(g_device)) return true;
    const auto start=hitch::Clock::now();
    const auto prepare = [&] {
        try { return painter.init(g_device) && painter.init_scene_pipeline(); }
        catch (const std::bad_alloc &) { return false; }
    };
    bool ready;
    if (startup) {
        ShaderStartupScopes errors;
        ready=prepare();
        ready=errors.finish() && ready;
    } else {
        // Error scopes are device-global. Do not intercept the unrelated
        // submit worker's errors when the first band is prepared in play.
        ready=prepare();
    }
    if (!ready) painter.reset();
    std::fprintf(stderr,"[native-rgb24-pipelines] owner=%s result=%s ms=%.3f\n",
        startup ? "startup" : "first-band",ready ? "ready" : "fallback",hitch::ms_since(start));
    return ready;
}

bool init(Mode m, const SurfaceTarget *target) {
    atlas_dma::consumer = nullptr;
    atlas_dma::side_consumer = nullptr;
    authored_scene::wide_geometry_owner.store(false,std::memory_order_release);
    if (m == Mode::off) return false;
    g_dense_classic = {};
    g_dense_classic_pool.reset(); // new renderer/device lifetime, not a DAR change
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
    g_render_percent = m == Mode::primary && target ? render_percent : 0;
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
    const bool early_locale = target && target->width && target->height && !locale_root.empty() &&
                              os::env("PS2_GPU_BENCH").empty() && os::env("PS2_GPU_REPLAY_VERIFY").empty() &&
                              os::env("PS2_GPU_PROFILE").empty();
    if (early_locale) configure_hd(at1::hd::Consumer::UserHdLoading::background);
#ifdef _WIN32
    const bool windows = true;
#else
    const bool windows = false;
#endif
    if (!select_backend(windows, target)) {
        if (g_render_percent) {
            std::fprintf(stderr, "[video] native PC scene requires a surface-compatible GPU; refusing software GS fallback\n");
        }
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

    if (const std::string spec = os::env("PS2_GPU_PROFILE"); !spec.empty()) {
        char path[512] = {};
        unsigned long long a = 0, z = 0;
        if (std::sscanf(spec.c_str(), "%llu,%llu,%511s", &a, &z, path) == 3) {
            g_profile_out = os::open(path, "w");
            g_profile_from = a;
            g_profile_to = z;
        }
    }
    if (const std::string spec = os::env("PS2_GPU_BENCH"); !spec.empty()) {
        unsigned long long at = 0, reps = 20;
        if (std::sscanf(spec.c_str(), "%llu,%llu", &at, &reps) >= 1 && at > 1) {
            g_bench.configured = true;
            g_bench.vblank = at;
            g_bench.reps = std::clamp<unsigned long long>(reps, 1, 500);
        }
    }
    if(const std::string spec=os::env("PS2_GPU_REPLAY_VERIFY");!spec.empty()) {
        unsigned long long frame=0;bool valid=!g_bench.configured && spec.size()<=18;
        for(char ch:spec){if(ch<'0'||ch>'9'){valid=false;break;}frame=frame*10+unsigned(ch-'0');}
        if(!valid||frame<2)std::fprintf(stderr,"[gpu-replay] invalid/conflicting frame request; verifier disabled\n");
        else {g_replay_verify=true;g_bench.configured=true;g_bench.vblank=frame;}
    }
    g_midpoint_repeat_enabled=g_replay_verify&&os::env("PS2_GPU_MIDPOINT_PRESENT")=="1";
    const bool window_scene = g_render_percent && !g_bench.configured && !g_profile_out && target;
    if (window_scene && !window_scene_extents_fit(target->width, target->height, g_render_percent)) {
        std::fprintf(stderr, "[video] initial drawable %ux%u at %d%% exceeds native scene GPU limits "
                             "(storage %llu, buffer %llu, texture2D %u); choose a smaller render percentage or drawable\n",
                     target->width, target->height, g_render_percent,
                     static_cast<unsigned long long>(g_video_limits.maxStorageBufferBindingSize),
                     static_cast<unsigned long long>(g_video_limits.maxBufferSize), g_video_limits.maxTextureDimension2D);
        return false;
    }
    const auto replay_copy_source=g_replay_verify?WGPUBufferUsage_CopySrc:WGPUBufferUsage_None;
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
    // PS2_SHARP_2D: how upscaled 2D art (text, icons, menus) is filtered, see SHARP in gs.wgsl: 0 plain bilinear, 1 sharp (the
    // default), 2 sharpest
    if (const char *sharp = std::getenv("PS2_SHARP_2D")) g_sharp_2d = std::clamp<std::uint32_t>(static_cast<std::uint32_t>(std::atoi(sharp)), 0u, 2u);
    g_copy_words = (1u << 20) * g_scale * g_scale;
    if (const int tile = std::atoi(os::env("PS2_TILE").c_str()); tile == 4 || tile == 8 || tile == 16) g_tile = tile;
    tiles::configure(static_cast<int>(g_scale), g_tile);
    g_field_words = (1u << 19) * g_scale * g_scale;
    g_vram = make_buffer(static_cast<std::uint64_t>(kMemorySize) * g_scale * g_scale, WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst);
    std::vector<std::uint32_t> tables;
    swizzle_tables(tables);
    g_swizzle = tables;
    // Fixed-frame diagnostics retain synchronous replacement timing. The
    // windowed player can display original art while optional HD files arrive.
    const auto hd_loading = target && !g_bench.configured ? at1::hd::Consumer::UserHdLoading::background :
                                                           at1::hd::Consumer::UserHdLoading::immediate;
    if (!early_locale) configure_hd(hd_loading);
    const bool hd_enabled = g_hd.enabled();
    if (!os::env("PS2_EXACT_SELFTEST").empty()) exact_selftest();
    g_tables = make_buffer(tables.size() * 4, WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst | replay_copy_source);
    wgpuQueueWriteBuffer(g_queue, g_tables, 0, tables.data(), tables.size() * 4);
    g_clut = make_buffer(static_cast<std::uint64_t>(kClutSlots) * kClutEntries * 4, WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc | WGPUBufferUsage_CopyDst);
    g_scratch = make_buffer((static_cast<std::uint64_t>(g_copy_words) + 2ull * g_field_words) * 4, WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc);
    g_cache = make_buffer(static_cast<std::uint64_t>(kCacheWords) * 4, WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst | replay_copy_source);
    g_decoded = make_buffer((static_cast<std::uint64_t>(kCachedWords) + kDecodedWords) * 4, WGPUBufferUsage_Storage | replay_copy_source);  // the kept textures, then this submit's pictures
    if (const char *decode = std::getenv("PS2_DECODE")) g_decode = std::atoi(decode) != 0;
    if (const char *batch = std::getenv("PS2_DECODE_BATCH")) g_decode_batch = std::atoi(batch) != 0;
    if (const char *cache = std::getenv("PS2_DECODE_CACHE")) g_dec_on = std::atoi(cache) != 0, g_dec_small = std::atoi(cache) != 2;  // 0 off, 2 not for small batches
    g_dec_stat = !os::env("PS2_DECODE_CACHE_STAT").empty();
    dec_reset();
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

    WGPUBindGroupLayoutEntry le[8] = {};
    const WGPUBufferBindingType types[8] = {WGPUBufferBindingType_Storage, WGPUBufferBindingType_ReadOnlyStorage, WGPUBufferBindingType_Uniform,
                                            WGPUBufferBindingType_ReadOnlyStorage, WGPUBufferBindingType_Storage, WGPUBufferBindingType_Storage,
                                            WGPUBufferBindingType_ReadOnlyStorage, WGPUBufferBindingType_Storage};
    for (int i = 0; i < 8; ++i) {
        le[i] = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
        le[i].binding = static_cast<std::uint32_t>(i);
        le[i].visibility = WGPUShaderStage_Compute;
        le[i].buffer.type = types[i];
        le[i].buffer.hasDynamicOffset = i == 2;
        le[i].buffer.minBindingSize = i == 2 ? kParamStride : 0;
    }
    WGPUBindGroupLayoutDescriptor ld = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    ld.entryCount = 8;
    ld.entries = le;
    g_layout = wgpuDeviceCreateBindGroupLayout(g_device, &ld);
    WGPUPipelineLayoutDescriptor pld = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    pld.bindGroupLayoutCount = 1;
    pld.bindGroupLayouts = &g_layout;
    g_pipeline_layout = wgpuDeviceCreatePipelineLayout(g_device, &pld);

    // One shader ABI owns all native UI, texture and exact-sampling features.
    WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
    source.code = view(kGsShader);
    WGPUShaderModuleDescriptor md = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    md.nextInChain = &source.chain;
    // DXC and the other compilers fuse a*b+c differently; with DXC the shader spells the fused sums out (EXPLICIT_FMA in gs.wgsl).
    const bool uses_dxc = g_dx12_compiler && std::strcmp(g_dx12_compiler, "DXC") == 0;
    const bool explicit_fma = uses_dxc && os::env("PS2_EXPLICIT_FMA") != "0";
    if (explicit_fma) std::fprintf(stderr, "[gpu] shader sums written as fma() (DXC)\n");
    const auto compile_start = std::chrono::steady_clock::now();
    // wgpu normally adds its own run-time checks to the shader: every buffer index clamped where the graphics API does not
    // bound it already, and a counter in every loop that breaks out after very many rounds. gs.wgsl keeps its indices inside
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
    if(target && !g_bench.configured) {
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
    // make_mip() already suppresses every mip draw with PS2_MIPMAP=0. Do not
    // compile its unused variant anyway (tens of seconds on FXC).
    const char *mipmap = std::getenv("PS2_MIPMAP");
    const bool mip_enabled = !(mipmap && mipmap[0] == '0');
    const int scale = static_cast<int>(g_scale), tile = g_tile;
    const std::uint32_t sharp = g_sharp_2d;
    const bool has_hd = hd_enabled || battle::active;
    // `mip`: the draw program that reads mipmap levels (HAS_MIP in gs.wgsl); without it the program is the plain one
    const auto make_pipeline = [&module, scale, tile, sharp, explicit_fma, has_hd](int entry, bool mip) {
        WGPUComputePipelineDescriptor cd = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        const char *name = entry==kPipelines ? "raster_native" : kEntryPoints[entry];
        cd.label = view(name);
        cd.layout = g_pipeline_layout;
        cd.compute.module = module.get();
        cd.compute.entryPoint = view(name);
        WGPUConstantEntry constants[7];
        std::size_t count = 0;
        const auto set = [&](const char *key, double value) {
            constants[count] = WGPU_CONSTANT_ENTRY_INIT;
            constants[count].key = view(key);
            constants[count].value = value;
            ++count;
        };
        set("SCALE", static_cast<double>(scale));
        set("TILE", static_cast<double>(tile));
        set("EXPLICIT_FMA", explicit_fma ? 1.0 : 0.0);
        set("SHARP", static_cast<double>(sharp));
        set("HAS_MIP", mip ? 1.0 : 0.0);
        set("HAS_HD", has_hd ? 1.0 : 0.0);
        set("HAS_EXACT_RT", !mip ? 1.0 : 0.0);
        cd.compute.constantCount = count;
        cd.compute.constants = constants;
        const auto start = std::chrono::steady_clock::now();
        WGPUComputePipeline pipeline = wgpuDeviceCreateComputePipeline(g_device, &cd);
        const auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        std::fprintf(stderr, "[shader-startup] backend=%s compiler=%s entry=%s mip=%d ms=%.0f result=%s\n",
                     g_shader_backend, g_dx12_compiler ? g_dx12_compiler : "native", name, mip ? 1 : 0, ms, pipeline ? "ok" : "failed");
        if (!pipeline)
            std::fprintf(stderr, "[gpu] required %s shader (mip=%d) failed; refusing partial renderer or reduced quality\n", name, mip ? 1 : 0);
        else if (mip)
            std::fprintf(stderr, "[gpu] mipmap draw program compiled in %.0f ms\n", ms);
        return pipeline;
    };

    constexpr int native_entry = kPipelines, mip_entry = kPipelines + 1;
    struct PendingPipelines {
        std::array<WGPUComputePipeline, kPipelines + 2> handles{};
        ~PendingPipelines() { for (auto handle : handles) if (handle) wgpuComputePipelineRelease(handle); }
    } pending;
    const bool vulkan = std::strcmp(g_shader_backend, "vulkan") == 0;
    std::array<int, kPipelines + 2> jobs;
    int job_count = 0;
    // On Vulkan, start the three driver-heavy raster variants together. Any
    // lane that finishes early can drain the shorter jobs; none wait for gameplay.
    if (mip_enabled) jobs[job_count++] = mip_entry;
    if (vulkan && window_scene) jobs[job_count++] = native_entry;
    if (vulkan) jobs[job_count++] = kRaster;
    for (int i = 0; i < kPipelines; ++i)
        if (!vulkan || i != kRaster) jobs[job_count++] = i;
    if (!vulkan && window_scene) jobs[job_count++] = native_entry;

    std::atomic<int> next_job{0};
    const auto compile = [&] {
        for (int n; (n = next_job.fetch_add(1, std::memory_order_relaxed)) < job_count;) {
            const int entry = jobs[n];
            const bool mip = entry == mip_entry;
            pending.handles[entry] = make_pipeline(mip ? kRaster : entry, mip);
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
        const int worker_count = uses_dxc ? 0 : int(mip_enabled) + int(vulkan && window_scene);
        for (int i = 0; i < worker_count; ++i) {
            try { workers[i].thread = std::thread(compile); }
            catch (const std::system_error &) {
                std::fprintf(stderr, "[gpu] shader worker unavailable; compiling on remaining startup lanes\n");
                break;
            }
        }
        compile();
    }
    const bool no_shader_errors = shader_errors.finish();
    const auto has_pipeline = [&](int entry) { return pending.handles[entry] != nullptr; };
    if (!no_shader_errors || !std::all_of(jobs.begin(), jobs.begin() + job_count, has_pipeline))
        throw std::runtime_error(mip_enabled && !has_pipeline(mip_entry)
            ? "Required mipmap GPU shader compilation failed"
            : "Required GPU shader compilation failed");

    for (int i = 0; i < kPipelines; ++i) g_pipelines[i] = std::exchange(pending.handles[i], nullptr);
    g_raster_native = std::exchange(pending.handles[native_entry], nullptr);
    g_raster_mip = std::exchange(pending.handles[mip_entry], nullptr);
    std::fprintf(stderr, "[gpu] %d shaders compiled in %.0f ms\n", kPipelines, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - compile_start).count());
    ensure_capacity();

    if (window_scene) {
        // Press Start's retail M6 atlas has a distinct RGBA8 additive PSO
        // with the localization pack. Use its exact indexed source only to
        // plan startup; draw admission still verifies live texels and CLUT.
        const auto *title_locale=g_hd.override_source("6a18a63fd2d34991-4d389934a77c9229-00001e24");
        const bool localized_title=title_locale && title_locale->layer==at1::hd::OverrideLayer::localization;
        hw::Context hc{g_device, g_queue, g_vram, g_tables, g_clut, g_layout, g_scale, kGsShader, vulkan, localized_title, post::drain};
        g_pc_scene = hw::scene_init(hc);
        if (!g_pc_scene) throw std::runtime_error("native PC scene initialization failed");
        ShaderStartupScopes authored_errors;
        const auto authored_ready=hw::authored_scene_init(g_device,g_queue);
        if (!authored_errors.finish() || !authored_ready)
            throw std::runtime_error("native scene material pipeline initialization failed");
        if (g_scale==1 && !original_rgb24_pair_requested()) {
            ShaderStartupScopes pair_errors;
            auto &pair=g_ordered_rgb24.painter;
            bool ready=false;
            try { ready=pair.init(g_device) && pair.init_scene_pair_pipeline(); }
            catch (const std::bad_alloc &) {}
            if (!pair_errors.finish() || !ready) pair.reset(); // optional: keep original tape
        }
        if (os::env("AT1_NEW_GAME_BAND_QA")=="1" && os::env("AT1_NEW_GAME_BAND_PREWARM_QA")=="1") {
            // Same owning thread and descriptors as first use. Optional QA
            // warming must not poison the ordinary retry or original raster.
            (void)prepare_rgb24_band_pipelines(true);
        }
        const auto rect = native_video::fit(static_cast<int>(target->width), static_cast<int>(target->height), g_options.widescreen);
        const auto size = native_video::scene_extent(rect.width, rect.height, g_render_percent);
        native_scene_extent(size.width, size.height, native_video::kAt1RasterWidth, native_video::kAt1RasterHeight, g_options.widescreen);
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
        atlas_dma::consumer = draw_atlas_cell_u;
        // Production geometry uses the ordinary source writer and scene_batch.
        // Never install the former private side painter as a second owner.
        authored_scene::wide_geometry_owner.store(g_pc_scene,std::memory_order_release);
    }
    startup.completed = true;
    return true;
}

namespace {bool draw_hud_caption(const State &,const at1::native_ui::Canvas &,const char **);}
bool draw_native_ui(const State &state, const at1::native_ui::Canvas &canvas, const char **reason) {
    if (reason) *reason = nullptr;
    const auto refuse = [&](const char *why) { if (reason) *reason = why; return false; };
    native_ui_bridge::Target target;
    // Validate before mutating the native submit arena.
    // Refusal changes no arena, batch, CLUT, target or presentation state.
    if (g_mode != Mode::primary) return refuse("non-primary-renderer");
    if (!g_device || !g_pipelines[kNativeUi]) return refuse("native-ui-pipeline-unavailable");
    if (!native_ui_bridge::admit(state, canvas, target, reason)) return false;
    if(at1::hud_packets::active)return draw_hud_caption(state,canvas,reason);
    const auto writes=native_ui_bridge::write_rect(target,canvas);
    // Preserve acceptance (and the caller's original register retirement),
    // but an entirely clipped canvas cannot write either framebuffer bank.
    if (!writes) return true;
    at1::native_ui::PixelStream stream;
    bool compact = false;
    std::vector<std::uint32_t> glyph_words;
    bool direct_high=false;
    if (canvas.glyph_mode) {
        if (!canvas.glyph_opacity || canvas.glyphs.empty()) return true;
        try {
            if (!at1::native_ui::make_glyph_stream(canvas, glyph_words)) return refuse("glyph-stream-invalid");
            direct_high=at1::native_ui::direct_high_coverage(canvas);
        }
        catch (const std::bad_alloc &) { return refuse("native-ui-allocation"); }
    }
    if (!canvas.glyph_mode) {
        // Build owned native records before touching render state. Missing
        // memory refuses the native draw while the original guest path is live.
        try { compact = at1::native_ui::make_pixel_stream(canvas, stream); }
        catch (const std::bad_alloc &) { return refuse("native-ui-allocation"); }
    }
    // Source-over with zero alpha is a true no-op, including CT32 alpha and
    // CT24's physical high byte. Never clear the previous framebuffer here.
    if (compact && !stream.count) return true;
    const auto x = at1::native_ui::target_x(canvas);
    const auto width = at1::native_ui::target_width(canvas);
    flush_all(); // retire preceding uploads/batch BEFORE our independent canvas
    hw::SceneCanvas scene;
    if (g_pc_scene) {
        hw::scene_position(static_cast<std::uint32_t>(g_commands.size()));
        scene = hw::scene_canvas(target, canvas, static_cast<std::uint32_t>(g_param_records.size() * kParamStride));
        if (!scene.logical_w) native_ui_bridge::for_each_write_page_run(target,writes,[&](auto lo,auto hi) {
            hw::scene_writer(lo,hi,target.psm);
        });
        // Direct access to dense pixels for output-area sampling. Both
        // renderers share this one source payload and parameter record.
        if (scene.width) compact = false;
    }
    const auto &payload = canvas.glyph_mode ? glyph_words : compact ? stream.words : canvas.rgba;
    const auto count = compact ? stream.count : width * canvas.height;
    const auto pixels = arena_append(reinterpret_cast<const std::uint8_t *>(payload.data()), payload.size() * 4);
    const auto param = push_params({target.bp, target.bw, std::uint32_t(x), std::uint32_t(canvas.y),
        width, canvas.height, pixels, target.left, target.right, target.top, target.bottom, target.psm,
        canvas.raster_scale, direct_high ? 6u : at1::native_ui::high_glyphs(canvas) ? 4u : canvas.glyph_mode ? 2u : std::uint32_t(compact), count, canvas.width, std::uint32_t(canvas.x),
        scene.logical_w, scene.logical_h, scene.x, scene.y, scene.width, scene.height, std::uint32_t(scene.widescreen),
        0,scene.source_x,scene.source_y,std::uint32_t(scene.logical_w!=0)});
    dispatch_linear(kNativeUi, count * g_scale * g_scale, param);
    native_ui_bridge::for_each_write_page_run(target,writes,[&](auto lo,auto hi) {
        const Range r{lo,hi};
        hd_written(r, target.psm);
        mark_rendered(r);
        if (g_dec_on) stamp_pages(r, true);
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

bool draw_authored_rgb24_band(const State &s, const Vertex *v, std::span<const std::uint8_t> rgb) {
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
    auto viewport=scene.width;
    if (scene.x_scale!=1.f) {
        if (scene.x_scale!=.75f || scene.width%8) return false;
        viewport=scene.width*3/4;
    }
    try {
        auto &painter=g_ordered_rgb24.painter;
        if (!prepare_rgb24_band_pipelines(false)) return false;
        auto source=painter.prepare_source({rgb,rgb},w,h);
        if (!source) return false;
        const auto map=g_ordered_rgb24.band_map(target,w,h);
        if (!map) return false;
        auto job=painter.prepare_band_publication(*source,{0x80808080u,0x80000044u,unsigned(c.test),
            unsigned(c.frame>>32),128,false,bool(s.colclamp),bool(s.pabe)},g_vram,map,scene.color,
            {scene.width,scene.height,w,scene.logical_h,0,0,(scene.width-viewport)/2,viewport});
        if (!g_ordered_rgb24.append_band(frontier,std::move(job))) return false;
    } catch (const std::bad_alloc &) { return false; }
    hd_written(written,psm);
    mark_rendered(written);
    if (g_dec_on) stamp_pages(written,true);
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
WindowReceipts encode_window_ui(WGPURenderPassEncoder pass,at1::window_ui::FittedViewport fitted) {
    WindowReceipts receipts{};
    if(!g_window_pipeline || !g_surface_width || !g_surface_height)return receipts;
    const auto current=at1::window_ui::display();
    if(current.drawable_width!=int(g_surface_width) || current.drawable_height!=int(g_surface_height))return receipts;
    const auto layers=g_window_pictures.shown(current);
    for(unsigned i=0;i<layers.size();++i)if(const auto &layer=layers[i];layer && layer->gpu->group) {
        const bool hud=layer->packet.layer==at1::window_ui::Layer::hud;
        const auto instances=hud ? at1::window_ui::hud_fitted_instances(current,fitted)
                                 : std::optional<std::uint32_t>{0};
        if(!instances)continue;
        wgpuRenderPassEncoderSetViewport(pass,0,0,float(g_surface_width),float(g_surface_height),0,1);
        if(hud)wgpuRenderPassEncoderSetScissorRect(pass,unsigned(fitted.x),unsigned(fitted.y),
                                                   unsigned(fitted.width),unsigned(fitted.height));
        else wgpuRenderPassEncoderSetScissorRect(pass,0,0,g_surface_width,g_surface_height);
        wgpuRenderPassEncoderSetPipeline(pass,g_window_pipeline);
        wgpuRenderPassEncoderSetBindGroup(pass,0,layer->gpu->group,0,nullptr);
        wgpuRenderPassEncoderDraw(pass,6,std::uint32_t(layer->packet.draws.size()),0,*instances);
        receipts[i]={layer->packet.frame,layer->packet.space.display.revision,layer->packet.owner_epoch,layer->packet.layer};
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
            wgpuQueueWriteBuffer(g_queue,pending->gpu->draws,draw_offset,packet.draws.data()+draws,draw_bytes-draw_offset);
            if(atlas_bytes>atlas_offset)
                wgpuQueueWriteBuffer(g_queue,pending->gpu->atlas,atlas_offset,packet.atlas.data()+pixels,atlas_bytes-atlas_offset);
            pending->packet=std::move(packet);return true;
        }
        auto layer=std::make_shared<WindowLayer>();layer->packet=std::move(packet);
        layer->gpu=std::make_shared<WindowLayer::Payload>();
        auto &gpu=*layer->gpu;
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
        wgpuQueueWriteBuffer(g_queue,gpu.surface,0,surface,sizeof surface);
        wgpuQueueWriteBuffer(g_queue,gpu.draws,0,layer->packet.draws.data(),draw_bytes);
        wgpuQueueWriteBuffer(g_queue,gpu.atlas,0,layer->packet.atlas.data(),atlas_bytes);
        // A late/dropped source cannot overwrite a retained page. Once sealed
        // a layer is immutable; an encoded async job owns its references.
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
                                       const Vertex *v,int count) {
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
    if (count>=2 && scene_static_sprite_texture(setup,rec)) {
        // Bounded QA negative control: discard only the old title-strip
        // mitigation. Leave certified sampling for all other sprite shapes.
        bool unclamped_strip = false;
        if (setup[14] == PSMCT24 && setup[15] == (10u | 5u<<8) &&
            v[0].u == 8 && v[0].v == 8 && v[1].u == 640*16+8 && v[1].v == 32*16+8) {
            static const bool unclamped = [] {
                const auto *mode = std::getenv("PS2_AT1_TITLE_ORIGINAL");
                if (!mode || std::strcmp(mode,"unclamped")) return false;
                std::fputs("[native-title] QA restored unmitigated 640x32 CT24 sampling\n",stderr);
                return true;
            }();
            unclamped_strip = unclamped;
        }
        if (!unclamped_strip) rec[1]|=hw::kSceneStaticSprite;
    }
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
void draw_native_unclipped(const State &st, std::uint64_t attr, const SetupCache &cache,
                           std::uint32_t (&record)[kPrimWords],const hse::RasterKey *hse_key,
                           const std::uint32_t *s,const Vertex *vertices,int vertex_count) {
    if (!g_pc_scene) return;
    const char *refusal = nullptr;
    if (!hw::scene_unclipped_visible(s,record,0,&refusal)) {
        const auto frame = frame_count();
        if (scene_audit_includes(frame))
            hw::scene_audit_wide_refusal(hw::WideRefusal::visibility,refusal,frame,
                static_cast<std::uint32_t>(g_commands.size()),{s[1],s[2],s[3],s[5],s[6]});
        return;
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
            return;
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
    mark_scene_static_material(s,record,vertices,vertex_count);
    record[0]=0; record[2]=0; record[3]=std::uint32_t(b.maxx)|(std::uint32_t(b.maxy)<<16);
    b.prims.append(record,kPrimWords);

    const auto material=plan_hd(1);
    note_clut_setup(b.setups.data()); // native-only off-scissor draw has no canonical raster
    auto batch=scene_input(b,b.prims.data(),1);
    batch.wide_only=true;
    record_scene_input(b,batch,material);
    reset_batch(); // discard the temporary shape; canonical queue is unchanged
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

static bool atlas_cell_sampling_enabled() {
    return !g_hd.source_keys() && (!g_hd.enabled() || g_hd.locale_only_palette_tracking());
}

static void draw_impl(const State &st, const Vertex *v, int count, const atlas_dma::Cell *cell) {
    const auto *q38_neighbour=q38_source::neighbour(st,v,count);
    auto fringe_proof = q38_neighbour ? std::exchange(g_fringe_at_tag,{}) : std::nullopt;
    const auto *const hse_key=hse::raster_scope?hse::take_raster(&st,v,count):nullptr;
    if (g_image.active && !g_image.pending.empty()) flush_image();
    if (draw_original_hud(st,v,count))return;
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
    std::array<std::uint32_t,kSetupWords> cell_setup;
    const bool clamp_cell = [&] {
        if (!cell || prim!=4 || count!=3 || cache.mip[0] || !atlas_cell_sampling_enabled()) return false;
        std::array<std::uint32_t,2> bounds;
        if (!native_sprite_sampling::atlas_cell_u(setup,*cell,v,bounds)) return false;
        // Immutable per-material setup for both rasterizers. Hazard tracking
        // and the source-key request retain the real registers and footprint.
        std::copy_n(setup,kSetupWords,cell_setup.begin());
        cell_setup[7]=bounds[0]; cell_setup[18]=bounds[1];
        setup=cell_setup.data();
        return true;
    }();
    const std::uint32_t flags = cache.flags;
    const bool fst = flags & 16u, iip = flags & 1u;
    const int ofx = static_cast<int>(c.xyoffset & 0xFFFFu), ofy = static_cast<int>((c.xyoffset >> 32) & 0xFFFFu);
    const int scax0 = static_cast<int>(setup[10] & 0xFFFFu), scax1 = static_cast<int>(setup[10] >> 16);
    const int scay0 = static_cast<int>(setup[11] & 0xFFFFu), scay1 = static_cast<int>(setup[11] >> 16);
    const auto sx = [&](const Vertex &p) { return (static_cast<float>(p.x) - static_cast<float>(ofx)) / 16.0f; };
    const auto sy = [&](const Vertex &p) { return (static_cast<float>(p.y) - static_cast<float>(ofy)) / 16.0f; };
    const float samples = static_cast<float>(g_scale);

    std::uint32_t rec[kPrimWords] = {};
    int minx, miny, maxx, maxy;
    switch (prim) {
    case 3: case 4: case 5: {
        if (count < 3) return;
        // the corners, the edge rule and the box as vectors (setup.hpp; tests/draw_setup.cpp checks it against the scalar arithmetic)
        int box[4];
        if (!prim_setup::triangle(rec, box, v, ofx, ofy, samples, setup[10], setup[11], fst, iip)) {
            hse::raster_decline(hse_key,hse::RasterStage::culled);
            return;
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
        if (x < scax0 || x > scax1 || y < scay0 || y > scay1) return;
        rec[1] = 3;
        rec[4] = static_cast<std::uint32_t>(x);
        rec[5] = static_cast<std::uint32_t>(y);
        attrs(rec, 0, v[0], fst, nullptr);
        rec[24] = v[0].z;
        break;
    }
    default:
        return;
    }

    minx = std::max(minx, 0);
    miny = std::max(miny, 0);
    maxx = std::min(maxx, 2047);
    maxy = std::min(maxy, 2047);
    if (minx > maxx || miny > maxy) {
        draw_native_unclipped(st,attr,cache,rec,hse_key,setup,v,count);
        hse::raster_decline(hse_key,hse::RasterStage::culled);
        return;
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
            // The same holds for a 24-bit colour buffer: write_frame (gs.wgsl) keeps bits 24 to 31 of a PSMCT24 word. Gundam vs. Zeta Gundam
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
    if (setups && !clamp_cell && b.setup_serial == cache.serial && same_caption) {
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
        // An unmarked primitive sharing TEX0 may belong to the next cell.
        b.setup_serial = clamp_cell ? 0 : cache.serial;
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
    // shader then filters between those samples instead of between whole texels (kUpscaledSource, sample_upscaled in gs.wgsl). Only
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
    mark_scene_static_material(setup,rec,v,count);
    rec[0] = setup_index;
    rec[2] = static_cast<std::uint32_t>(minx) | (static_cast<std::uint32_t>(miny) << 16);
    rec[3] = static_cast<std::uint32_t>(maxx) | (static_cast<std::uint32_t>(maxy) << 16);
    if (g_pc_scene && prim==6 && count==2) {
        if (const auto *p=at1::hud_packets::active_portrait; p && p->first.portrait.invocation &&
            at1::hud_packets::current(*p)) {
            const auto xyz=[](const Vertex &a) {return std::uint64_t(a.x)|(std::uint64_t(a.y)<<16)|(std::uint64_t(a.z)<<32);};
            if (xyz(v[0])==p->first.actual && xyz(v[1])==p->second.actual) {
                if (b.portrait_count==b.portraits.size()) b.portrait_overflow = true;
                else b.portraits[b.portrait_count++] = {std::uint32_t(b.prims.size()/kPrimWords),p->first};
            }
        }
    }
    if (at1::hud_packets::active_scene_party && g_pc_scene && prim==6 && count==2 && !cell && !q38_neighbour) {
        if (const auto part=scene_party_sprite(v,unsigned(b.prims.size()/kPrimWords))) {
            // One stock member, not a complete-party finish. Draw unchanged.
            if (b.party_count==b.party.size()) b.party_overflow=true;
            else b.party[b.party_count++]=*part;
        }
    }
    if (g_pc_scene && !cell && q38_neighbour) append_fringe_neighbour(b,rec,q38_neighbour,std::move(fringe_proof),st);
    else append_batch_shape(b,rec);
    static_assert(kPrimWords==28&&kSetupWords==40);
    if(at1_scene_provenance::active.claim&&!g_hd.enabled()&&!g_profile_out)
        at1_scene_provenance::gpu_shape(g_serial,b.prims.begin+b.prims.size()-kPrimWords,rec[1]&kKindMask);
    if(hse_key && !g_profile_out)
        hse::raster_append(*hse_key,g_serial,b.prims.begin+b.prims.size()-kPrimWords,rec[1]&kKindMask);
    // Every kStreamStep shapes of a big batch go to the tile helper at once (tiles.hpp), so its lists are mostly built when the batch ends.
    if (const std::size_t words = b.prims.size(); words % (kPrimWords * tiles::kStreamStep) == 0) {
        const std::uint32_t shapes = static_cast<std::uint32_t>(words / kPrimWords);
        if (g_stream) tiles::feed(g_stream, b.prims.data(), shapes);
        else if (tiles_to_helper() && tiles::backlog() < tiles::kMaxBacklog) g_stream = tiles::open(b.prims.data(), shapes);
    }
    if (g_exact.pending_valid || g_exact.state == 1) exact_follow(rec, setup);  // it does nothing else (most shapes: a call saved)
    b.minx = std::min(b.minx, minx);
    b.miny = std::min(b.miny, miny);
    b.maxx = std::max(b.maxx, maxx);
    b.maxy = std::max(b.maxy, maxy);
    if (b.prims.size() >= kPrimWords * 65536) {
        g_why = kWhySize;
        emit_all();
    }
}

void draw(const State &st, const Vertex *v, int count) {
    draw_impl(st,v,count,nullptr);
}

static void draw_atlas_cell_u(const State &st, const Vertex *v, int count, atlas_dma::Cell cell) {
    draw_impl(st,v,count,&cell);
}

static void draw_qmap_apron(const State &st, std::span<const atlas_dma::SideQuad> source) {
    if (source.empty() || source.size() > hw::kSceneSideQuadLimit || !g_pc_scene || g_mode != Mode::primary ||
        g_scale != 1 || !(st.prmodecont & 1u) || g_bench.configured || g_profile_out ||
        g_device_lost.load(std::memory_order_acquire)) return;
    std::array<hw::SceneSideQuad, hw::kSceneSideQuadLimit> quads;
    const std::uint32_t offset = source.front().offset;
    if (std::any_of(source.begin(),source.end(),[offset](const auto &q) { return q.offset != offset; })) return;
    unsigned count = 0;
    for (const auto &q : source) {
        // Each source quad owns its material and context. An unsupported
        // neighbour at the same GIF boundary must not erase admitted work.
        if (q.context > 1u || q.fog_color > 0x1000000u ||
            std::any_of(q.strip.begin(),q.strip.end(),[](const auto &v) {
                return v.x16 > 65535u || v.y16 > 65535u;
            })) continue;
        State state = st;
        if (q.fog_color <= 0xffffffu) state.fogcol = q.fog_color;
        state.prim = 0x174u | (std::uint64_t(q.context)<<9);
        auto &c = state.ctx[q.context];
        c.tex0 = q.tex0; // private material; never call load_clut or update the GS descriptor
        // MXL=0 and bilinear MMAG/MMIN use only TEX0. MTBA describes
        // later mip addresses, and the LOD controls cannot select them.
        if ((c.tex1 & 0x1fcu) != 0x60u || (c.tex0 >> 51) != (1u<<10)) continue; // CSM1, CT32, CSA0, CLD1
        auto &dst = quads[count++];
        make_setup(state,state.prim,dst.setup.data());
        dst.cbp = (q.tex0 >> 37) & 0x3fffu;
        dst.fog = q.fog;
        dst.rgba = q.rgba;
        dst.atlas_u={};
        if(atlas_cell_sampling_enabled() && q.cell.left<=q.cell.right && q.cell.top<=q.cell.bottom) {
            // Both strip triangles must own the same complete source cell.
            // Use the normal triangle sampler validator, not an independent
            // side-only heuristic or UV extrema guessed from a texture ID.
            std::array<Vertex,4> uv{};
            for(unsigned i=0;i<uv.size();++i){uv[i].u=q.strip[i].u16;uv[i].v=q.strip[i].v16;}
            std::array<std::uint32_t,2> first{},last{};
            if(native_sprite_sampling::atlas_cell_u(dst.setup.data(),q.cell,uv.data(),first) &&
               native_sprite_sampling::atlas_cell_u(dst.setup.data(),q.cell,uv.data()+1,last) && first==last)
                dst.atlas_u=first;
        }
        const int ofx = c.xyoffset & 65535u, ofy = (c.xyoffset >> 32) & 65535u;
        for (unsigned i = 0; i < q.strip.size(); ++i) {
            const auto &v = q.strip[i];
            dst.strip[i] = {(int(v.x16)-ofx)/16.f,(int(v.y16)-ofy)/16.f,v.z,v.u16,v.v16};
        }
    }
    if (!count) return;
    // Materialize the original prefix, including transfers, before recording
    // the native read. The next GIF tag cannot enter this batch; subsequent
    // uploads/copies therefore remain after the native op on the command tape.
    flush_all();
    const auto command = static_cast<std::uint32_t>(g_commands.size());
    if (std::any_of(g_ordered_rgb24.items.begin(),g_ordered_rgb24.items.begin()+g_ordered_rgb24.size,
                    [command](const auto &op) { return op.before == command; })) return;
    const auto frame = frame_count();
    const auto added = hw::scene_qmap_apron(std::span(quads).first(count),command,frame);
    if (scene_audit_includes(frame))
        std::fprintf(stderr,"[at1-qmap-apron] frame=%llu command=%u offset=%u quads=%u/%u\n",
            static_cast<unsigned long long>(frame),command,offset,added,count);
}

namespace {
using SpritePair = std::array<Vertex,2>;

// Source-side adapter: one effective material and an explicit ordered list
// of complete quads. No GIF interpretation, owner IDs, tile expansion or
// later alternate-list replay. The render owner inserts the typed transfer
// and the existing hardware draw at the next canonical command boundary.
bool draw_owned_sprites(const State &state, std::span<const SpritePair> sprites,
                        const std::shared_ptr<const at1::hd::Image> &image) {
    if (g_mode != Mode::primary || g_bench.configured || g_profile_out || !g_device ||
        !g_scale || g_scale > 4 || sprites.empty() || sprites.size() > hw::kOwnedSpriteLimit) return false;
    if (hw::kOwnedSpriteWidth*g_scale > g_video_limits.maxTextureDimension2D ||
        hw::kOwnedSpriteHeight*g_scale > g_video_limits.maxTextureDimension2D) return false;
    const auto attr = state.prmodecont&1 ? state.prim : (state.prim&7)|(state.prmode&~7ull);
    const auto &c = state.ctx[(attr>>9)&1];
    if ((attr&7)!=6 || bool(attr&16)!=bool(image) || (state.dthe&1u) || (state.scanmsk&3u)) return false;
    std::uint32_t setup[kSetupWords]{}, mip[kMipWords]{};
    const auto flags = make_setup(state,attr,setup);
    make_mip(state,attr,mip);
    const auto &s = setup;
    if (s[3]>1 || !s[2] || s[2]*64u>hw::kOwnedSpriteWidth || s[4] ||
        (flags&(64u|128u|1024u)) || ((flags&512u) && ((s[7]>>8)&3u)!=1)) return false;
    if (image && (!(flags&16u) || s[14]>1 || mip[0] || (c.clamp&0xau) || image->format!=4 ||
        !image->width || image->width>hw::kOwnedSpriteWidth || !image->height || image->height>hw::kOwnedSpriteHeight ||
        image->blocks.size()!=std::size_t(image->width)*image->height)) return false;
    // SrcAlpha in an UNORM target cannot express an overbright factor.
    // Admit supported blend equations with bounded factors only.
    const auto alpha = (s[7]>>12)&255u;
    if ((flags&8u) && alpha!=0x44 && alpha!=0x48) return false;
    unsigned max_a = s[20]&255u, min_a = flags&32768u ? 0 : max_a;
    if (image && s[14]==0 && (flags&(8u|8192u))==(8u|8192u)) {
        max_a = 0; min_a = 255;
        for (const auto rgba : image->blocks) {
            max_a=std::max(max_a,rgba>>24); min_a=std::min(min_a,rgba>>24);
        }
    }
    const auto tex_alpha = [&](const Vertex &v,unsigned a) {
        if (!image || !(flags&8192u)) return unsigned(v.a);
        const auto tfx = (s[7]>>20)&3u;
        if (!tfx) return (a*v.a)>>7;
        return tfx==2 ? a+v.a : a;
    };
    const bool zwrite = (flags&(512u|32u))==512u;
    if (zwrite && (sprites.size()!=1 || s[6]!=PSMZ16S)) return false;
    const auto sx = int(c.xyoffset&65535u), sy = int(c.xyoffset>>32&65535u);
    const int sc_l = s[10]&65535u, sc_t = s[11]&65535u;
    const int sc_r = std::min(s[2]*64u,unsigned((s[10]>>16)+1u));
    const int sc_b = std::min(hw::kOwnedSpriteHeight,unsigned((s[11]>>16)+1u));
    if (s[10]>>16>=s[2]*64u || s[11]>>16>=hw::kOwnedSpriteHeight) return false;
    int left=sc_r, top=sc_b, right=sc_l, bottom=sc_t;
    std::array<std::uint32_t,kPrimWords*hw::kOwnedSpriteLimit> prims{};
    bool blend_reads_destination = (flags&8u) && alpha!=0x44;
    std::uint32_t count=0;
    for (const auto &[a,b] : sprites) {
        const int x0=int(a.x)-sx, y0=int(a.y)-sy, x1=int(b.x)-sx, y1=int(b.y)-sy;
        if (((x0|x1|y0|y1)&15) || x1<=x0 || y1<=y0 ||
            ((flags&8u) && tex_alpha(b,max_a)>128u)) return false;
        const int l=std::max(sc_l,x0/16), t=std::max(sc_t,y0/16), r=std::min(sc_r,x1/16), d=std::min(sc_b,y1/16);
        if (l>=r || t>=d) continue;
        left=std::min(left,l); top=std::min(top,t); right=std::max(right,r); bottom=std::max(bottom,d);
        blend_reads_destination |= bool(flags&8u) && tex_alpha(b,min_a)!=128u;
        auto *p=prims.data()+count++*kPrimWords;
        p[1]=1; p[4]=f2u(float(x0)/16); p[5]=f2u(float(y0)/16);
        p[6]=f2u(float(x1-x0)/16); p[7]=f2u(float(y1-y0)/16);
        attrs(p,0,a,flags&16u,nullptr); attrs(p,1,b,flags&16u,nullptr); p[24]=b.z;
    }
    if (!count) return true;
    const auto color = pages(s[1],s[2],s[3],left,top,right-1,bottom-1);
    const auto depth = zwrite ? pages(s[5],s[2],s[6],left,top,right-1,bottom-1) : Range{};
    if (color.hi>kMemorySize || (zwrite && (depth.hi>kMemorySize || color.overlaps(depth.lo,depth.hi)))) return false;
    hw::Context ctx{g_device,g_queue,g_vram,g_tables,g_clut,g_layout,g_scale,kGsShader};
    if (!hw::owned_sprites_init(ctx) || !hw::owned_sprites_ready()) return false;
    flush_all(); // earlier uploads/draws must be visible at the import and to later readers
    const auto at = g_arena.size(), params = g_param_records.size();
    const auto extra = image ? (image->blocks.size()+5ULL)*4 : 0;
    const auto data_bytes = (at+g_shapes.begin)*4ULL + extra;
    const auto alloc_bytes = data_bytes<=g_data_size ? g_data_size :
        std::max<std::uint64_t>(g_data_size*2,(data_bytes+(4u<<20)-1)&~((4ull<<20)-1));
    if (alloc_bytes > std::min(g_video_limits.maxBufferSize,g_video_limits.maxStorageBufferBindingSize)) return false;
    const std::array<std::uint32_t,4> rect{unsigned(left),unsigned(top),unsigned(right-left),unsigned(bottom-top)};
    bool committed = false;
    std::uint32_t pixel = ~0u;
    try {
        std::uint32_t material=~0u;
        if (image) {
            pixel = arena_append(image->blocks.data(),image->blocks.size()*4);
            const std::uint32_t descriptor[]{pixel,image->width,image->height};
            material=arena_append(descriptor,sizeof descriptor);
        }
        const auto param = push_params({s[1],s[2],s[3],rect[0],rect[1],rect[2],rect[3],zwrite,s[5],s[6],
                                        std::min(prims[24],s[23])})*kParamStride;
        hw::scene_position(static_cast<std::uint32_t>(g_commands.size()));
        const hw::SceneBatch batch{prims.data(),count,setup,1,s[1],s[2],s[3],s[5],s[6],
            bool(flags&512u),zwrite,left,top,right-1,bottom-1,nullptr,0,frame_count()};
        committed = hw::owned_sprites(batch,material,param,rect,count!=1 || blend_reads_destination);
    } catch (const std::bad_alloc &) { }
    if (!committed) {
        g_arena.used=at;
        g_param_records.resize(params);
        return false;
    }
    if (image) g_texture_resident.admit(pixel,image,0,g_serial);
    const auto written = [](const Range &r,unsigned psm) {
        if (g_pc_scene) hw::scene_writer(r.lo,r.hi);
        hd_written(r,psm);
        mark_rendered(r);
        if (g_dec_on) stamp_pages(r,true);
    };
    written(color,s[3]);
    if (zwrite) written(depth,s[6]);
    return true;
}

void emit_title(const State &s, const Vertex (&v)[2], std::shared_ptr<const at1::hd::Image> image,
                hw::TitleLayer layer = hw::TitleLayer::none) {
    emit_all();
    g_title_backdrop.batch = std::move(image);
    g_title_backdrop.batch_layer = layer;
    ++g_setup_generation;
    draw(s, v, 2);
    emit_all();
    ++g_setup_generation;
    g_title_backdrop.batch.reset();
    g_title_backdrop.batch_layer = hw::TitleLayer::none;
}

FmvPicture certify_fmv_picture(const State &s, const Vertex (&v)[2],
                               const std::shared_ptr<const at1::hd::Image> &image, const char *&stage) {
    // draw_fmv is reached only by FrameReplay::kick, after the entire IMAGE
    // stream, sampled bytes and strip kicks were authenticated. Its whole
    // draw can still depend on old color: accept only a complete overwrite.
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
    WGPUBindGroupEntry entries[]{WGPU_BIND_GROUP_ENTRY_INIT,WGPU_BIND_GROUP_ENTRY_INIT};
    entries[0].buffer=painter.source;
    entries[1].binding=1; entries[1].buffer=g_scene_pixels;
    auto bd=WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    bd.layout=painter.layout; bd.entryCount=std::size(entries); bd.entries=entries;
    auto group=wgpuDeviceCreateBindGroup(g_device,&bd);
    if (!group) return false;
    const std::uint32_t info[8]{size.width,size.height,pitch,image->width,image->height,picture.linear};
    post::drain(); // previous submitted source owns both buffers until queued
    wgpuQueueWriteBuffer(g_queue,painter.source,0,info,sizeof info);
    if (painter.uploaded != image) {
        wgpuQueueWriteBuffer(g_queue,painter.source,sizeof info,image->blocks.data(),image->blocks.size()*4);
        painter.uploaded=image;
    }
    g_fmv_seal={group,size.width,size.height};
    return true;
}

void fmv_scene_encode(WGPUCommandEncoder enc) {
    const auto seal=std::exchange(g_fmv_seal,{});
    auto pass=wgpuCommandEncoderBeginComputePass(enc,nullptr);
    wgpuComputePassEncoderSetPipeline(pass,g_fmv_painter.pipeline);
    wgpuComputePassEncoderSetBindGroup(pass,0,seal.group,0,nullptr);
    wgpuComputePassEncoderDispatchWorkgroups(pass,(seal.width+7)/8,(seal.height+7)/8,1);
    wgpuComputePassEncoderEnd(pass);
    wgpuComputePassEncoderRelease(pass);
    wgpuBindGroupRelease(seal.group);
}
}

bool can_draw_fmv() {
    return g_mode == Mode::primary && g_device && !g_bench.configured && !g_profile_out &&
        !g_title_backdrop.count && !g_title_backdrop.batch && !g_image.active;
}

void draw_fmv(const State &s, const Vertex (&v)[2], std::shared_ptr<const ::at1::hd::Image> image) {
    const SpritePair pair{v[0],v[1]};
    if (draw_owned_sprites(s,{&pair,1},image)) {
        // Assign after canonical color/depth publication retired earlier
        // writers; later overlapping writes revoke this exact generation.
        const auto &c=s.ctx[0];
        const auto bp=(c.frame&511u)*32u;
        if (auto *bank=fmv_bank(bp); bank && g_pc_scene) {
            const char *stage;
            *bank=certify_fmv_picture(s,v,image,stage);
            if (bank->image && g_raster_seal.wide) bank->after_wide_seal=g_raster_seal.frame;
            static unsigned admitted=4, refused=8;
            auto &budget=bank->image ? admitted : refused;
            if (budget) {
                --budget;
                std::fprintf(stderr,"[native-fmv-bank] bank=%x result=%s FRAME=%llx TEST=%llx TEX0=%llx TEX1=%llx ALPHA=%llx CLAMP=%llx RGBA=%02x,%02x,%02x,%02x\n",
                    unsigned(bp),stage,(unsigned long long)c.frame,(unsigned long long)c.test,(unsigned long long)c.tex0,
                    (unsigned long long)c.tex1,(unsigned long long)c.alpha,(unsigned long long)c.clamp,
                    unsigned(v[1].r),unsigned(v[1].g),unsigned(v[1].b),unsigned(v[1].a));
            }
        }
        g_fmv_list_draws.fetch_add(1,std::memory_order_relaxed);
        return;
    }
    g_fmv_raster_draws.fetch_add(1,std::memory_order_relaxed);
    emit_title(s,v,std::move(image));
}

bool prepare_title(const State &s, const at1_title_backdrop::Plan &plan) {
    auto &title = g_title_backdrop;
    if (g_mode != Mode::primary || !g_device || g_bench.configured || g_profile_out || title.count || g_image.active ||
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
        if (g_pc_scene) hw::scene_writer(to.lo, to.hi, dpsm);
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
    if (g_dec_on) destination([](const Range &to) { stamp_pages(to, true); });
    const std::uint32_t read = push_params({static_cast<std::uint32_t>(buf) & 0x3FFFu, static_cast<std::uint32_t>(buf >> 16) & 0x3Fu, static_cast<std::uint32_t>(buf >> 24) & 0x3Fu,
                                            static_cast<std::uint32_t>(pos) & 0x7FFu, static_cast<std::uint32_t>(pos >> 16) & 0x7FFu, w, h});
    const std::uint32_t write = push_params({static_cast<std::uint32_t>(buf >> 32) & 0x3FFFu, static_cast<std::uint32_t>(buf >> 48) & 0x3Fu, static_cast<std::uint32_t>(buf >> 56) & 0x3Fu,
                                             static_cast<std::uint32_t>(pos >> 32) & 0x7FFu, static_cast<std::uint32_t>(pos >> 48) & 0x7FFu, w, h,
                                             static_cast<std::uint32_t>(pos >> 59) & 3u});
    dispatch_linear(kCopyRead, w * h * g_scale * g_scale, read);
    dispatch_linear(kCopyWrite, w * h * g_scale * g_scale, write);
}

static void fringe_before_neighbour_clut(const q38_source::Receipt &source, std::uint64_t upper) {
    g_fringe_at_tag.reset();
    const auto tex0 = source.tex0;
    if (!g_pc_scene || g_mode != Mode::primary || g_bench.configured || g_profile_out ||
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
    const auto mirrors_unchanged = [] {
        return g_current_clut.hd == g_hd.palette_observation() &&
               g_current_clut.battle == g_battle_probe.palette_observation();
    };
    if (locale_reuse && !g_current_clut.legacy && current_clut_source_unchanged(rec) && mirrors_unchanged()) {
        // The catalog can be published between palette requests. Bind it just
        // as on the physical load path, then recheck both CPU shadow owners.
        hd_bind_sources();
        if (mirrors_unchanged()) { reuse_current(); return; }
    }
    const bool native_latch = cpsm == PSMCT32 && !csm && rec[6] && !observe &&
                              !clut_batch_reference() && clut_source_trackable(rec);
    if (native_latch) {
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
    if (g_clut_loads >= clut_submit_load_limit()) {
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
    {  // word 10: the slot entries the load writes, for load_clut in gs.wgsl (clut_entry): the first, and how many from there (wrapping at 512)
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
    if (g_dec_on) id_clut(op.rec);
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
    if (!may_open && !hw::scene_attachment_for_buffers(color,zbp,zpsm).generation) return false;
    if (!authored_scene_frontier()) return false;
    const auto target=hw::scene_attachment_for_buffers(color,zbp,zpsm);
    return target.generation && hw::append_authored_scene(target,group);
}

void flush() {
    if (g_mode == Mode::off) return;
    flush_all();
    submit();
    g_hd.publish_ready();
    wt::frame();
    if (stat::g_on) stat::frame_end();
    dec_stat_frame();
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
    if (!g_bench.configured || g_bench.done) return;
    ++g_vblanks;
    if (g_bench.capturing) {
        // Two source boundaries only for the explicitly enabled motion probe.
        // Ordinary benchmarking/fixed-frame verification retain their duration.
        if(!g_replay_verify||!at1_scene_capture::enabled.load(std::memory_order_relaxed)||g_vblanks>g_bench.vblank)
            bench_run();
        else if(g_vblanks==g_bench.vblank)
            g_replay_first_frame_end=g_bench.subs.size();
    }
    else if (g_vblanks + 1 == g_bench.vblank) bench_start();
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
    const bool copied = read_back(g_scale == 1 ? g_vram : g_scratch, bytes, memory + offset, offset, true, profile, &copy_key.revision);
    if (candidate && copied) page_cache_promote(copy_key, memory + offset, profile);
}

bool pull_native_capture_page(std::uint8_t *page, std::uint32_t bank_offset, std::uint32_t page_offset) {
    static const bool enabled = [] {
        const char *v = std::getenv("AT1_NATIVE_CAPTURE_BANK");
        return !v || std::strcmp(v, "1") == 0;
    }();
    if (!enabled || !page || (bank_offset != 0 && bank_offset != kNativeCaptureBankBytes) ||
        page_offset < bank_offset || page_offset - bank_offset >= kNativeCaptureBankBytes ||
        g_scale != 1 || !g_readback || g_pending.busy ||
        !page_cache_scope(page_offset, kDownloadPageBytes)) return false;
    auto &bank = g_native_capture_bank;
    flush_all();
    const auto profile = rb::render_token();
    auto key = page_key(bank_offset);
    if (!(bank.valid && bank.key == key && page_cache_empty_work())) {
        // A cache hit already completed the copy of this exact revision. Each
        // guest-writing job invalidates it before handoff, so hits need not
        // wait for a presentation-only job still in Finish or Present.
        { rb::Scope draining(profile, rb::gpu_drain_before_ns); post::drain(); }
        if (!bank.bytes) bank.bytes.reset(new (std::nothrow) std::uint8_t[kNativeCaptureBankBytes]);
        if (!bank.bytes) return false;
        bank.valid = false;
        // Completion may pump notifications, but never borrow a newer layout
        // or device identity for a copy already recorded into the command queue.
        const bool copied = read_back(g_vram, kNativeCaptureBankBytes, bank.bytes.get(), bank_offset, true,
                                      profile, &key.revision);
        if (!copied || !(key == page_key(bank_offset)) ||
            !(page_cache_scope(page_offset, kDownloadPageBytes) && page_cache_empty_work())) return false;
        bank.key = key;
        bank.valid = true;
        bank.maps.fetch_add(1, std::memory_order_relaxed);
    }
    std::memcpy(page, bank.bytes.get() + (page_offset - bank_offset), kDownloadPageBytes);
    bank.pages.fetch_add(1, std::memory_order_relaxed);
    return true;
}

void read_state(std::vector<std::uint32_t> &vram, std::uint32_t &scale, std::vector<std::uint32_t> &clut) {
    page_cache_admit(); // conservative save invalidation, full scaled reads unchanged
    flush_all();
    submit();
    scale = g_scale;
    vram.resize(static_cast<std::size_t>(kMemorySize / 4) * g_scale * g_scale);
    read_back(g_vram, vram.size() * 4, vram.data());
    clut.resize(kClutEntries);
    read_back(g_clut, kClutEntries * 4, clut.data(), static_cast<std::uint64_t>(g_clut_slot) * kClutEntries * 4);
}

void write_state(const std::vector<std::uint32_t> &vram, std::uint32_t scale, const std::vector<std::uint32_t> &clut) {
    if(g_replay_verify&&g_bench.capturing)replay_refuse("state-load-during-capture");
    reset_downloads(true); // before direct queue writes; canceled maps cannot deliver/promote
    wait_idle();
    scene_rgb_reset();
    if (stat::g_on) stat::state_loaded();
    dec_reset();  // memory and palette are new: nothing kept is valid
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
        wgpuQueueWriteBuffer(g_queue, g_vram, 0, vram.data(), vram.size() * 4);
    } else {
        std::vector<std::uint32_t> layers(words * to);
        for (std::size_t w = 0; w < words; ++w)
            for (std::uint32_t k = 0; k < to; ++k) layers[w * to + k] = vram[w * from];
        wgpuQueueWriteBuffer(g_queue, g_vram, 0, layers.data(), layers.size() * 4);
    }
    if (clut.size() >= kClutEntries) wgpuQueueWriteBuffer(g_queue, g_clut, static_cast<std::uint64_t>(g_clut_slot) * kClutEntries * 4, clut.data(), kClutEntries * 4);
    fmv_written({0,kMemorySize});
    if (g_pc_scene) hw::scene_reset();
    wait_idle();
}

void stats() {
    if (g_native_bank_clears)
        std::fprintf(stderr,"[native-bank-clear] commands=%llu raster_omitted=%llu raster_prefixes=%llu\n",
                     static_cast<unsigned long long>(g_native_bank_clears),
                     static_cast<unsigned long long>(g_native_bank_raster_omitted),
                     static_cast<unsigned long long>(g_native_bank_clears-g_native_bank_raster_omitted));
    if (g_dense_generation)
        std::fprintf(stderr,"[at1-native-effect-summary] generated=%llu reused=%llu\n",
            static_cast<unsigned long long>(g_dense_generation-g_dense_reused),
            static_cast<unsigned long long>(g_dense_reused));
    if (const auto sealed=g_retained_revision.load(std::memory_order_relaxed)) std::fprintf(stderr,"[gpu] retained pictures: sealed=%llu native_success=%llu unseen_token_retirements=%llu\n",
        static_cast<unsigned long long>(sealed),static_cast<unsigned long long>(g_retained_unique.load()),
        static_cast<unsigned long long>(g_unseen_retired.load()));
    const auto load = [](const auto &n) { return static_cast<unsigned long long>(n.load(std::memory_order_relaxed)); };
    const auto whole_hits=load(g_whole_upload_hits), whole_fills=load(g_whole_upload_fills), whole_fallbacks=load(g_whole_upload_fallbacks);
    if (const auto pages=load(g_native_capture_bank.pages))
        std::fprintf(stderr,"[native-capture-bank] pages=%llu bank_maps=%llu\n",pages,load(g_native_capture_bank.maps));
    const auto fmv_list=load(g_fmv_list_draws), fmv_raster=load(g_fmv_raster_draws);
    if (fmv_list || fmv_raster)
        std::fprintf(stderr,"[native-fmv-render] list_admitted=%llu raster_fallback=%llu\n",fmv_list,fmv_raster);
    if (whole_hits || whole_fills || whole_fallbacks) std::fprintf(stderr,
        "[native-new-game-pair] pc_scene_publications=%llu\n", static_cast<unsigned long long>(g_native_rgb24_pairs));
    if (whole_hits || whole_fills || whole_fallbacks)
        std::fprintf(stderr,"[native-new-game-io] resident_reads=%llu host_uploads=%llu arena_fallback=%llu\n",
                     whole_hits, whole_fills, whole_fallbacks);
    std::fprintf(stderr,"[gpu] CLUT: %llu superseded direct-color dispatches omitted\n",
                 static_cast<unsigned long long>(g_clut_dispatches_covered));
    std::fprintf(stderr,"[gpu] CLUT: %llu loads replaced by native latch reuse\n",
                 static_cast<unsigned long long>(g_clut_native_rebound));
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
    if (tiles::owner()) finish_tiles(true);  // the lists of the batches that were flushed but not submitted yet count in the fingerprint below; not from the emulation thread,
                                             // which calls this at the end of a run while the window thread may still be placing jobs (a crash at the end, 2026-11-11)
    tiles::report();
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
    std::fprintf(stderr, "[gpu] live submission limit=%u capture limit=%u oldest-fence waits=%llu\n",
                 LiveSubmissions::limit, LiveSubmissions::capture_limit,
                 static_cast<unsigned long long>(g_live_submissions.waits.load(std::memory_order_relaxed)));
    std::fprintf(stderr,"[gpu] CLUT: %llu requests, %llu current-slot reuses (generation-checked, no-HD/locale-only)\n",
                 static_cast<unsigned long long>(g_clut_requests),
                 static_cast<unsigned long long>(g_clut_reused - g_clut_native_rebound));
    std::fprintf(stderr, "[gpu] mipmaps: %llu setups (%llu shapes) read levels above 0, %llu setups (%llu shapes) only pick the filter per pixel\n",
                 static_cast<unsigned long long>(g_mip_setups), static_cast<unsigned long long>(g_mip_shapes), static_cast<unsigned long long>(g_filter_setups),
                 static_cast<unsigned long long>(g_filter_shapes));
}

void configure_surface() {
    page_cache_resource_changed(); // surface-only: invalidate reuse, do NOT cancel transfers
    require_live_device();
    post::drain();  // no present of the old swap chain may be in flight
    g_raster_seal = {};
    g_retained_presented.store(false, std::memory_order_relaxed);
    if (g_surface_width > g_video_limits.maxTextureDimension2D || g_surface_height > g_video_limits.maxTextureDimension2D) {
        std::fprintf(stderr, "[video] drawable %ux%u exceeds granted maxTextureDimension2D=%u; choose a smaller client size/desktop mode\n",
                     g_surface_width, g_surface_height, g_video_limits.maxTextureDimension2D);
        std::exit(EXIT_FAILURE);
    }
    std::fprintf(stderr, "[video] GPU drawable %ux%u; preferred aspect %s with centered black bars; guest grid %ux\n",
                 g_surface_width, g_surface_height, g_options.widescreen ? "16:9" : "4:3", g_scale);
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
    for (const bool wide : {false, g_options.widescreen}) {
        const auto view = native_video::fit(int(width), int(height), wide);
        if (!scene_extent_fits(native_video::scene_extent(view.width, view.height, percent))) return false;
    }
    return true;
}

// Physical storage belongs to the configured drawable, not to a source DAR,
// guest bank, or proof of initialized pixels. A movie may still leave a real
// classic reader on the other bank; keep its normal clear/admission rules.
static void prepare_dense_classic(std::uint32_t width, std::uint32_t height, int percent) {
    const auto rect=native_video::fit(int(width),int(height),false);
    const auto extent=native_video::scene_extent(rect.width,rect.height,percent);
    if (g_dense_classic_pool && g_dense_classic_pool->width==extent.width &&
        g_dense_classic_pool->height==extent.height) return;
    g_dense_classic_pool.reset(); // outstanding commands still hold their own storage refs
    if (!g_pc_scene || !g_raster_native || !scene_extent_fits(extent)) return;
    const auto pitch=scene_copy_pitch(extent);
    const auto plane=pitch*extent.height;
    const auto limit=std::min<std::uint64_t>({128u<<20,g_video_limits.maxStorageBufferBindingSize,g_video_limits.maxBufferSize});
    if (plane>limit) return;
    const bool with_depth=plane<=limit/2;
    try {
        auto target=std::make_shared<DenseEffectTarget>();
        target->width=extent.width; target->height=extent.height;
        target->pitch=static_cast<std::uint32_t>(pitch/4);
        target->depth_at=with_depth ? static_cast<std::uint32_t>(plane/4) : 0;
        auto desc=WGPU_BUFFER_DESCRIPTOR_INIT;
        desc.label=view("ordered native 4:3 color/depth");
        desc.size=plane*(with_depth ? 2 : 1);
        desc.usage=WGPUBufferUsage_Storage|WGPUBufferUsage_CopySrc;
        post::drain(); // optional error scopes are device-global, even for scale-only settings
        ShaderStartupScopes errors;
        target->pixels=wgpuDeviceCreateBuffer(g_device,&desc);
        if (errors.finish() && target->pixels) g_dense_classic_pool=std::move(target);
    } catch (const std::bad_alloc &) {} // optional mirror; the exact GS path remains available
}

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

static bool surface_attach_failed() {
    if (g_render_percent) {
        std::fprintf(stderr, "[video] output-driven raster cannot present to this surface; refusing SDL/software fallback\n");
        std::exit(EXIT_FAILURE);
    }
    if (!os::env("PS2_GPU_BACKEND").empty()) {
        std::fprintf(stderr, "[gpu] requested PS2_GPU_BACKEND cannot present to this surface; refusing SDL/software fallback\n");
        std::exit(EXIT_FAILURE);
    }
    return false;
}

bool attach_surface(const SurfaceTarget &target) {
    if (g_mode != Mode::primary || !g_device) {
        std::fprintf(stderr, "[gpu] surface attach refused: mode=%d device=%s\n", int(g_mode), g_device ? "ready" : "absent");
        return false;
    }
    post::drain();
    if (!prepare_surface(target)) return surface_attach_failed();
    WGPUSurfaceCapabilities caps = WGPU_SURFACE_CAPABILITIES_INIT;
    if (!surface_capabilities(g_adapter, caps)) {
        wgpuSurfaceCapabilitiesFreeMembers(caps);
        wgpuSurfaceRelease(g_surface);
        g_surface = nullptr;
        return surface_attach_failed();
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
        return surface_attach_failed();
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
    prepare_dense_classic(target.width,target.height,g_render_percent);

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
        return surface_attach_failed();
    }
    // The first authored HUD must not compile shaders inside a queue message.
    // Resolve the attachment format and prepare both window compositors here.
    if (g_window_format != g_surface_format) {
        g_window_pictures.reset();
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
    prepare_dense_classic(width,height,g_render_percent);
}

const char *configure_window_video(std::uint32_t width, std::uint32_t height,
                                   int render_percent, int present_mode, int frame_latency) {
    if (!g_surface || !g_blit || !g_pc_scene || g_device_lost.load(std::memory_order_acquire) || !tiles::owner())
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
    prepare_dense_classic(width,height,checked);
    const auto view=native_video::fit(int(width),int(height),g_options.widescreen);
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

// The parameters of the display kernel (gs.wgsl): the picture of the main read circuit, where to put it in the scratch buffer, and the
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
    std::fprintf(stderr, "[video] GS fallback raster: %ux%u distinct samples%s -> %dx%d fitted output\n",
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
                 static_cast<unsigned long long>(frame), sealed ? "pc" : "gs", blit[0], blit[1], blit[5], blit[6],
                 fitted.width, fitted.height, fitted.x, fitted.y,
                 unsigned(non_movie_source), detail[0], detail[1], detail[2], detail[3], detail[4], detail[5], reason);
}


bool seal_pc_scene(const DisplaySource &src, native_video::Rect rect, std::uint32_t (&blit)[8],
                   std::uint64_t source_frame, bool non_movie_source, bool &target_wide, bool classic_stamp = false) {
    const auto prior = std::exchange(g_raster_seal,{});
    g_picture.texture_scene = false;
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
    const bool same_seal = bank_layout && !g_bench.configured &&
        prior.frame && source_frame > prior.last_source_frame && source_frame - prior.last_source_frame == 1 &&
        src.fbp==prior.bp && src.psm==prior.psm && g_blit_layout &&
        (prior.texture_generation ? g_scene_texture.group && prior.texture_generation==g_scene_texture.texture.generation :
            prior.pixels==g_scene_pixels && g_scene_group) &&
        !g_fmv_seal.group && !g_dense_classic_to_seal &&
        g_surface_width==prior.surface_w && g_surface_height==prior.surface_h &&
        g_render_percent==prior.render_percent;
    const bool movie_hold = same_seal && prior.wide && g_options.widescreen && g_hardware_scene_wide && classic_stamp && other_bank &&
        !movie_bank->image && other_bank->image && other_bank->after_wide_seal==prior.frame;
    if (movie_hold) rect = prior.fitted;
    const auto size = native_video::scene_extent(rect.width, rect.height, g_render_percent);
    const bool fits = scene_extent_fits(size);
    const bool classic_gameplay = bank_layout && same_projection && !target_wide && !g_options.widescreen &&
        !classic_stamp && !src.movie_observed && !movie && (!other_bank || !other_bank->image) && !g_bench.configured;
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
    const auto &classic = g_dense_classic;
    const bool ordered = (!scene.width || !same_projection) && !target_wide && !g_scene_target_wide && classic.target && !src.halved &&
        !src.overlay.active && !src.dbx && !src.dby && src.fbp==classic.bp && src.fbw==classic.bw && src.psm==classic.psm &&
        src.width==classic.width && src.height==classic.height;
    // No new native writer owns this source. The original 4:3 bank can
    // stay on its already-rendered pixels only while that exact color is
    // unchanged. Revoke on guest writes even if a working shadow mirrors them.
    const bool classic_hold = same_seal && !prior.wide && !target_wide && !g_options.widescreen && !src.movie_observed &&
        !classic_stamp && !movie && !ordered && !scene.width && (!prior.classic_raster || classic_raster);
    const bool hold = movie_hold || classic_hold;
    const native_video::SceneExtent produced=hold ? prior.raster : movie ? size : ordered ? native_video::SceneExtent{classic.target->width,classic.target->height} :
        native_video::SceneExtent{scene.width,scene.height};
    // Extent changes belong to the next source. Seal the already completed
    // picture at its own resolution instead of dropping it during the switch.
    if ((hold || movie || ordered || same_projection) && scene_extent_fits(produced) && g_blit_layout) {
        const auto pitch=scene_copy_pitch(produced);
        const auto bytes = pitch * produced.height;
        bool texture = hold && prior.texture_generation && g_scene_texture.group;
        if (!hold && !movie && !ordered && !g_bench.configured && !g_midpoint_repeat_enabled) {
            hw::scene_position(static_cast<std::uint32_t>(g_commands.size()));
            WGPUBindGroup group = nullptr;
            auto owned = hw::scene_seal_texture([](WGPUTextureView view, void *out) {
                auto &result = *static_cast<WGPUBindGroup *>(out);
                result = make_blit_group(g_scratch,0,WGPU_WHOLE_SIZE,view);
                return result != nullptr;
            }, &group);
            if (owned) {
                retire_scene_texture();
                g_scene_texture = {std::move(owned),group};
                texture = true;
            } else if (group) wgpuBindGroupRelease(group);
        }
        if (!texture && !hold && bytes > g_scene_capacity) {
            if (g_scene_group) wgpuBindGroupRelease(g_scene_group);
            if (g_scene_pixels) wgpuBufferRelease(g_scene_pixels);
            g_scene_pixels = make_buffer(bytes, WGPUBufferUsage_CopyDst | WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc);
            g_scene_group = g_scene_pixels ? make_blit_group(g_scene_pixels,0,bytes) : nullptr;
            g_scene_capacity = g_scene_group ? bytes : 0;
        }
        if ((texture || g_scene_group) && (!movie || queue_fmv_seal(*movie_bank,produced,static_cast<std::uint32_t>(pitch/4)))) {
            if (movie_hold) {
                target_wide = true;
                blit[5] = static_cast<std::uint32_t>(rect.width);
                blit[6] = static_cast<std::uint32_t>(rect.height);
            } else if (!hold && !movie && ordered) g_dense_classic_to_seal=classic.target;
            else if (!hold && !movie) {
                if (!texture) {
                    hw::scene_position(static_cast<std::uint32_t>(g_commands.size()));
                    hw::scene_seal(g_scene_pixels, static_cast<std::uint32_t>(pitch));
                }
#ifdef AT1_NATIVE_MODEL_SHADOW
                if (scene.current_bank && hw::model_motion_enabled()) {
                    const auto layout=ps2::gs::authored_scene::layout.load(std::memory_order_acquire);
                    g_picture.model_interval=hw::take_model_motion(source_frame,layout,scene.current_bank);
                    if (g_picture.model_interval && tail_trace::includes(source_frame))
                        std::fprintf(stderr,"[at1-model-picture] picture=%llu interval=%llu bank=%llu coverage=unproven\n",
                            (unsigned long long)source_frame,
                            (unsigned long long)g_picture.model_interval->interval.stamp.scene,
                            (unsigned long long)scene.current_bank);
                }
#endif
            }
            if (movie_hold) {
                // The movie writer owns the other bank. Until scanout really
                // flips, retain this exact immutable generation across every
                // adjacent source. fmv_written still revokes it on any physical
                // overlap; no render failure can turn an old frame into a hold.
                g_raster_seal = prior;
                g_raster_seal.last_source_frame = source_frame;
            } else if (bank_layout && !movie && source_frame && !src.movie_observed && !g_bench.configured &&
                ((target_wide && non_movie_source) || (!target_wide && !g_options.widescreen && !classic_stamp)))
                g_raster_seal = {source_frame,texture ? nullptr : g_scene_pixels,pages(src.fbp,src.fbw,src.psm,0,0,src.width-1,src.height-1),
                    src.fbp,src.psm,g_surface_width,g_surface_height,g_render_percent,rect,produced,target_wide,classic_raster,source_frame,
                    texture ? g_scene_texture.texture.generation : 0};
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
        const char *reason = sealed ? (movie_hold ? "exact wide bank before FMV flip" : classic_hold ? "unchanged native 4:3 bank" : movie ? "certified native FMV" : ordered ? "ordered native 4:3" : scene.reason) : movie ? "native FMV seal unavailable" : movie_waiting ? "FMV scanout bank not certified" : !same_projection ? "source projection changed" : !fits ? "PC target exceeds limits" :
                             !scene.width ? scene.reason : "PC seal resources unavailable";
        audit_scene(source_frame, sealed, non_movie_source || (movie_hold && sealed), blit, reason, scene.detail, rect);
        const char *owner = !sealed ? "gs" : movie_hold ? "fmv-hold" : classic_hold ? "classic-hold" :
                            movie ? "fmv" : ordered ? "classic-copy" : g_picture.texture_scene ? "texture" : "packed";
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
    const auto hardware_rect=native_video::fit(static_cast<int>(g_surface_width),static_cast<int>(g_surface_height),g_options.widescreen);
    auto hardware=native_video::scene_extent(hardware_rect.width,hardware_rect.height,g_render_percent);
    if (!scene_extent_fits(hardware)) hardware={};
    native_scene_extent(fits ? size.width : 0, fits ? size.height : 0,
                     logical ? src.width : native_video::kAt1RasterWidth, logical ? src.height : native_video::kAt1RasterHeight,
                     target_wide,hardware,g_options.widescreen);
    return sealed;
}

bool present(const DisplaySource &src, std::uint64_t frame, int aspect_override) {
    require_live_device();
    if (!g_surface) return false; // unhandled: the fallback caller still owns this source token
    post::drain(); // complete the old blit and surface attempt before reusing its fields
    const bool same_picture = g_scheduled_presentation && g_picture.available && frame && g_picture.frame == frame;
    retire_owned_midpoint(); // every source seal supersedes a synthetic retained repeat
    if (!same_picture) {
        // The scheduled queue barrier normally completes a requested capture
        // first. Direct/non-scheduled callers may still supersede a source.
        g_present_capture.discard(g_picture.capture_frame, "source replaced before capture");
        retire_pending_picture(frame); // supersession is not a failed native attempt
    }
    static PresentLog log;
    const double flush0 = log.flush, acquire0 = log.acquire, submit0 = log.submit, present0 = log.present;
    if (log.on) log.mark = PresentLog::Clock::now();
    flush_all();
    if (log.on) log.lap(log.flush);
    const std::uint32_t current = field_base(g_field), previous = field_base(g_field + 1);
    static const bool weave_off = std::getenv("PS2_NO_DEINTERLACE") != nullptr;
    const auto prior_frame = g_picture.frame;
    const bool adjacent = (!frame && !prior_frame) || (frame > prior_frame && prior_frame && frame - prior_frame == 1);
    const bool blend = src.halved && g_have_previous && adjacent &&
                       g_last_width == src.width && g_last_height == src.height && !weave_off;
    // An admitted native progressive picture owns a sealed color texture or
    // the packed scene buffer. Keep the original dispatch for field scanout
    // and explicit replay/benchmark observers; otherwise queue it only if
    // scene admission fails. The fallback still sees the current GS image.
    const bool keep_gs_display = src.halved || g_bench.configured;
    if (keep_gs_display) push_display(src, display_params(src, current));
    const bool requested_wide = aspect_override < 0 ? g_options.widescreen : aspect_override != 0;
    auto rect = native_video::fit(static_cast<int>(g_surface_width), static_cast<int>(g_surface_height), requested_wide);
    std::uint32_t blit[8] = {src.width * g_scale, src.height * g_scale, current, previous, blend ? 1u : 0u,
                                  static_cast<std::uint32_t>(rect.width), static_cast<std::uint32_t>(rect.height),
                                  native_video::presentation_options(ps2::video_options(), g_render_percent != 0)};
    bool resolved_wide = requested_wide;
#ifdef AT1_NATIVE_MODEL_SHADOW
    g_picture.model_interval.reset();
    g_picture.author_suffix={};
    g_picture.author_layout=ps2::gs::authored_scene::layout.load(std::memory_order_acquire);
#endif
    g_picture.pc_scene = seal_pc_scene(src, rect, blit, frame, aspect_override == 1, resolved_wide, aspect_override == 0);
    const bool gs_display = keep_gs_display || !g_picture.pc_scene;
    if (!keep_gs_display && gs_display) push_display(src, display_params(src, current));
    // The canonical source is still original 4:3. Only a complete native
    // scene may fill the wide view; a refused/unsupported frame is pillarboxed.
    const bool widescreen = resolved_wide && g_picture.pc_scene;
    g_picture.source_viewport_matches = requested_wide == widescreen;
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
    g_picture.revision = g_retained_revision.fetch_add(1,std::memory_order_relaxed)+1;
    // The compositor already has these pixels after the first successful
    // present. Give the next two nominal 60 Hz sources room before spending
    // swapchain credit on an idle duplicate. Long idle periods still repeat.
    // Window visibility is independent of DX12 source/blit fusion: Vulkan,
    // Metal and unfused workers need the same retained-picture budget.
    static const bool delay_repeats = [] { const char *v=std::getenv("AT1_DX12_REPEAT_GRACE"); return !v || std::strcmp(v,"0")!=0; }();
    g_picture.repeat_after = delay_repeats && g_scheduled_window_visible && !g_midpoint_repeat_enabled
        ? host_presentation::Clock::now() + std::chrono::milliseconds(34) : host_presentation::Clock::time_point{};
    g_window_pictures.seal(frame);
    if (!same_picture && scene_audit_includes(frame)) {
        const auto hud=g_window_pictures.shown(at1::window_ui::display())[0];
        std::fprintf(stderr,"[at1-native-hud-seal] frame=%llu scanout=%x/%u/%u scene=%u wide=%u hud_frame=%llu hud_epoch=%llu\n",
            static_cast<unsigned long long>(frame),src.fbp,src.fbw,src.psm,
            unsigned(g_picture.pc_scene),unsigned(widescreen),
            static_cast<unsigned long long>(hud?hud->packet.frame:0),
            static_cast<unsigned long long>(hud?hud->packet.owner_epoch:0));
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
    ++g_field;
    // A progressive fallback or diagnostic display also writes scratch, but
    // does not provide an interlaced field for the next picture to blend.
    g_have_previous = gs_display && src.halved;
    g_last_width = src.width;
    g_last_height = src.height;
    if (log.on) log.lap(log.flush);
    if (g_scheduled_presentation) {
        if (!same_picture) g_pending_present_frame.store(frame);
        // An open slot can show the scene in the same ordered GPU submit. Do
        // not drain that job on the host just to create a blit-only submit.
        // A captured source still owns its bounded deadline and exact token;
        // only the independently scheduled midpoint requires a separate slot.
        if (!g_scheduled_surface_visible || !g_surface_width || !g_surface_height ||
            g_midpoint_repeat_enabled || !host_presentation::source_edge.eligible(frame) || !can_post()) {
            if (tail_trace::includes(frame)) {
                const auto now=tail_trace::Clock::now();
                const unsigned flags=unsigned(g_scheduled_surface_visible) | unsigned(g_surface_width && g_surface_height)<<1 |
                    unsigned(g_midpoint_repeat_enabled)<<2 | unsigned(host_presentation::source_edge.eligible(frame))<<3;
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
    if (!host_presentation::begin()) {
        submit();
        if (!g_scheduled_presentation && frame) native_pointer_presented(frame, false);
        return true;
    }
    g_live_submissions.admit("source-surface", frame); // don't hold a swapchain image across a backlog wait
    const auto token = g_scheduled_presentation ? g_pending_present_frame.exchange(0) : frame;
    start_present(token, g_scheduled_presentation);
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
        acknowledge_present(token, true, g_encoded_window_receipts, g_picture.source_viewport_matches);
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

bool make_overlay_pipeline() {
    WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
    source.code = view(kOverlayShader);
    WGPUShaderModuleDescriptor md = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    md.nextInChain = &source.chain;
    WGPUShaderModule module = wgpuDeviceCreateShaderModule(g_device, &md);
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
    g_overlay.layout = wgpuDeviceCreateBindGroupLayout(g_device, &ld);
    WGPUPipelineLayoutDescriptor pld = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    pld.bindGroupLayoutCount = 1;
    pld.bindGroupLayouts = &g_overlay.layout;
    WGPUPipelineLayout pipeline_layout = wgpuDeviceCreatePipelineLayout(g_device, &pld);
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
    fragment.module = module;
    fragment.entryPoint = view("fs");
    fragment.targetCount = 1;
    fragment.targets = &color;
    WGPURenderPipelineDescriptor rd = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    rd.layout = pipeline_layout;
    rd.vertex.module = module;
    rd.vertex.entryPoint = view("vs");
    rd.fragment = &fragment;
    g_overlay.pipeline = wgpuDeviceCreateRenderPipeline(g_device, &rd);
    wgpuShaderModuleRelease(module);
    wgpuPipelineLayoutRelease(pipeline_layout);
    g_overlay.rect = make_buffer(16, WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
    if (!g_overlay.pipeline) std::fprintf(stderr, "[gpu] cannot make the overlay's pipeline: the quick menu is not shown\n");
    return g_overlay.pipeline != nullptr;
}

}  // namespace

void set_overlay(const std::uint32_t *rgba, std::uint32_t width, std::uint32_t height, std::uint32_t x, std::uint32_t y) {
    post::drain();
    g_retained_presented.store(false, std::memory_order_relaxed); // current pixels need the new overlay/clear
    if (!rgba || !width || !height || !g_surface) {
        g_overlay.on = false;
        return;
    }
    if (!g_overlay.pipeline && !make_overlay_pipeline()) return;
    const std::uint64_t bytes = static_cast<std::uint64_t>(width) * height * 4;
    if (bytes > g_overlay.capacity) {
        if (g_overlay.group) wgpuBindGroupRelease(g_overlay.group);
        if (g_overlay.pixels) wgpuBufferRelease(g_overlay.pixels);
        g_overlay.capacity = std::max<std::uint64_t>(bytes, 1u << 20);
        g_overlay.pixels = make_buffer(g_overlay.capacity, WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst);
        WGPUBindGroupEntry be[2] = {WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT};
        be[0].binding = 0;
        be[0].buffer = g_overlay.pixels;
        be[0].size = WGPU_WHOLE_SIZE;
        be[1].binding = 1;
        be[1].buffer = g_overlay.rect;
        be[1].size = 16;
        WGPUBindGroupDescriptor bd = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        bd.layout = g_overlay.layout;
        bd.entryCount = 2;
        bd.entries = be;
        g_overlay.group = wgpuDeviceCreateBindGroup(g_device, &bd);
    }
    wgpuQueueWriteBuffer(g_queue, g_overlay.pixels, 0, rgba, bytes);
    const std::uint32_t rect[4] = {x, y, width, height};
    wgpuQueueWriteBuffer(g_queue, g_overlay.rect, 0, rect, sizeof rect);
    g_overlay.x = x;
    g_overlay.y = y;
    g_overlay.width = width;
    g_overlay.height = height;
    g_overlay.on = g_overlay.group != nullptr;
}

void suspend_presentation() {
    post::drain(); // completion must retire its own immutable token first
    g_raster_seal = {};
    g_retained_presented.store(false, std::memory_order_relaxed); // restore needs a redraw
    g_present_capture.discard(g_picture.capture_frame, "presentation suspended");
    g_picture.capture_deadline = {};
    retire_owned_midpoint();
    g_midpoint_source_ack.store(0);
    retire_pending_picture();
}

void reset_presentation() {
    g_fmv_banks = {};
    if (auto seal=std::exchange(g_fmv_seal,{}); seal.group) wgpuBindGroupRelease(seal.group);
    g_dense_effect = {};
    g_dense_effect_pool.reset();
    g_native_effect_paints.clear();
    g_dense_classic = {};
    g_dense_classic_to_seal.reset();
    suspend_presentation();
    g_picture = {};
    retire_scene_texture();
    g_window_pictures.reset();
    g_hud_builder.reset();
    at1::window_ui::reset_presented();
    if (g_pc_scene) hw::scene_reset();
    g_field = g_last_width = g_last_height = 0;
    g_have_previous = false;
    post::g_blit_pending = false;
}

void set_scheduled_presentation(bool enabled) {
    if (g_scheduled_presentation == enabled) return;
    reset_presentation();
    g_scheduled_presentation = enabled;
    if (!enabled) g_present_capture.discard_all("presentation stopped");
}

void set_scheduled_surface_visible(bool visible) {
    static const bool fuse = [] { const char *v=std::getenv("AT1_FUSE_DX12_SOURCE"); return !v || std::strcmp(v,"0")!=0; }();
    g_scheduled_window_visible = visible;
    g_scheduled_surface_visible = fuse && visible && post::mode()==2 && std::strcmp(g_shader_backend,"dx12")==0;
}

bool pending_source_precedes(std::uint64_t next_source) {
    if (!g_scheduled_presentation || !g_scheduled_window_visible || next_source <= 1 ||
        host_presentation::source_edge.eligible(next_source) || g_owned_midpoint.group ||
        g_present_inflight.load(std::memory_order_acquire)) return false;
    const auto pending = g_pending_present_frame.load(std::memory_order_acquire);
    return pending == next_source - 1 && g_picture.frame == pending && scheduled_picture_available();
}

bool scheduled_picture_available() {
    return g_scheduled_presentation && g_picture.available && g_surface &&
           g_surface_width && g_surface_height && !g_device_lost.load(std::memory_order_acquire) &&
           host_presentation::source_edge.eligible(g_picture.frame);
}

bool scheduled_picture_needs_present() {
    // Skipping a repeat must not suppress the first present, an acquire retry,
    // or a distinct synthetic picture. No drain, WGPU call or clock read here.
    return !g_picture.revision || g_retained_presented.load(std::memory_order_acquire) != g_picture.revision || g_owned_midpoint.group ||
           g_picture.capture_deadline != host_presentation::Clock::time_point{};
}

bool scheduled_repeat_due() {
    return g_picture.repeat_after == host_presentation::Clock::time_point{} ||
           host_presentation::Clock::now() >= g_picture.repeat_after;
}

bool present_scheduled_picture(bool allow_idle_repeat, bool redraw) {
    if (!scheduled_picture_available() ||
        (g_scheduled_surface_visible && g_present_inflight.load(std::memory_order_acquire))) return false;
    if (redraw || scheduled_picture_needs_present()) {
        post::drain();
        // A worker can finish the source while the window is waiting for
        // ownership. Reclassify it before spending a slot on old pixels.
        if (redraw || scheduled_picture_needs_present()) return present_again();
    }
    if (!allow_idle_repeat || !scheduled_repeat_due()) return false;
    // CPU handoff is separate from GPU completion. Do not inspect the GPU
    // tracker until the post worker has stopped using it.
    if (!post::try_idle() || g_pending_present_frame.load(std::memory_order_acquire) ||
        !g_live_submissions.try_spare()) {
        // Let the host sleep on source work rather than spinning on an
        // already-due cap. Canonical attempts/redraws ignore this retry time.
        g_picture.repeat_after=host_presentation::Clock::now()+std::chrono::milliseconds(1);
        return false;
    }
    // The sole window/render owner hasn't handed off new work: the ordinary
    // path's drain and fence admission have nothing to wait for.
    return present_again();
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

bool present_again() {
    require_live_device();
    if (!g_surface || !g_picture.available || !g_surface_width || !g_surface_height) return false;
    if (g_scheduled_presentation && (!host_presentation::source_edge.eligible(g_picture.frame) ||
        (g_scheduled_surface_visible && g_present_inflight.load(std::memory_order_acquire)))) return false;
    post::drain();
    // Admission is before acquire (a capped acquired DX12 image would be stranded).
    if (!host_presentation::begin()) return false;
    // A timer may arrive between GS packets. Pending guest recording is not
    // part of the already submitted source, even on its first scheduled present.
    g_live_submissions.admit("retained", g_picture.frame); // before taking a source token or surface image
    // Fields, deinterlace selection and resolved DAR belong to the source.
    // Destination dimensions and host-only postfilter follow live settings.
    const auto rect = native_video::fit(static_cast<int>(g_surface_width), static_cast<int>(g_surface_height), g_picture.widescreen);
    std::memcpy(post::g_blit, g_picture.blit, sizeof post::g_blit);
    post::g_blit[5] = static_cast<std::uint32_t>(rect.width);
    post::g_blit[6] = static_cast<std::uint32_t>(rect.height);
    post::g_blit[7] = native_video::presentation_options(ps2::video_options(), g_render_percent != 0) | (g_picture.pc_scene ? kBlitScene : 0u) | (g_picture.texture_scene ? kBlitTexture : 0u); // live look on enlargement
    const bool midpoint=g_owned_midpoint.group&&
        g_owned_midpoint.surface_width==g_surface_width&&g_owned_midpoint.surface_height==g_surface_height&&
        midpoint_source_current(g_owned_midpoint.frame,g_owned_midpoint.serial_floor);
    if(!midpoint&&g_owned_midpoint.group)retire_owned_midpoint();
    auto frame = midpoint ? 0 : g_pending_present_frame.exchange(0);
    if(!midpoint)start_present(frame, true); // tentative midpoint defers its choice until acquire
    static FakeStatus fake;
    WGPUSurfaceTexture st = WGPU_SURFACE_TEXTURE_INIT;
    const auto acquire_from = PresentLog::Clock::now();
    const bool faked = fake.hit();
    if (faked && !fake.status) std::this_thread::sleep_for(std::chrono::seconds(12));
    if (faked && fake.status) st.status = static_cast<WGPUSurfaceGetCurrentTextureStatus>(fake.status);
    else {
        wt::Scope s(wt::kAcquire);
        require_live_device();
        const LiveStep step{LiveStep::acquire, "retained", g_picture.frame, 0, g_live_submissions.size};
        wgpuSurfaceGetCurrentTexture(g_surface, &st);
    }
    require_live_device();
    const double acquire_ms = std::chrono::duration<double, std::milli>(PresentLog::Clock::now() - acquire_from).count();
    const bool reconfigure = note_acquire(st.status, acquire_ms);
    if ((st.status != WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal && st.status != WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal) || !st.texture) {
        if (st.texture) wgpuTextureRelease(st.texture);
        if (reconfigure) configure_surface();
        if(midpoint)start_present(0); // finish the admitted attempt without losing the newer source
        acknowledge_present(frame, false);
        if(midpoint)retire_owned_midpoint(); // never displace a later deadline too
        return false;
    }
    WGPUTextureView target = wgpuTextureCreateView(st.texture, nullptr);
    require_live_device();
    if (!target) {
        wgpuTextureRelease(st.texture);
        if(midpoint)start_present(0); // finish the admitted attempt without losing the newer source
        acknowledge_present(frame, false);
        if(midpoint)retire_owned_midpoint(); // never displace a later deadline too
        return false;
    }
    // The existing async job carries the exact token, words and surface handles;
    // enqueue is not completion. drain() precedes replacement/reset/next acquire.
    post::g_blit_pending = true;
    post::g_present_texture = st.texture;
    {
        struct ResetOwnedRepeat {
            ~ResetOwnedRepeat() { g_use_owned_midpoint=false; }
        } reset_owned_repeat;
        if(midpoint) {
            g_use_owned_midpoint=midpoint_source_current(g_owned_midpoint.frame,g_owned_midpoint.serial_floor);
            if(g_use_owned_midpoint)post::g_blit[2]=post::g_blit[3]=0; // packed field is bound at its own offset
            else frame=g_pending_present_frame.exchange(0); // stale sample: present and ACK the newer original now
            start_present(frame, !g_use_owned_midpoint);
        }
        submit_retained_picture(target, frame);
    }
    if(midpoint)retire_owned_midpoint();
    post::g_present_texture = nullptr;
    if (post::g_presented_async) return false; // not yet a known native success
    WGPUStatus status;
    require_live_device();
    {
        const LiveStep step{LiveStep::present, "retained", g_picture.frame, 0, g_live_submissions.size};
        wt::Scope s(wt::kPresent);
        status = wgpuSurfacePresent(g_surface);
    }
    require_presented(status, "retained", g_picture.frame);
    acknowledge_present(frame, true, g_encoded_window_receipts, g_picture.source_viewport_matches);
    if (g_present_capture.pending()) g_present_capture.complete(g_device, true);
    wgpuTextureViewRelease(target);
    wgpuTextureRelease(st.texture);
    return true;
}

double busy_ms() {
    if (!g_measured) return 0.0;
    return static_cast<double>(g_measured_ns) / static_cast<double>(g_measured) * static_cast<double>(g_total_passes) / 1e6;
}

struct Copy {
    WGPUBuffer buffer = nullptr;
    std::uint64_t size = 0, order = 0;
    std::uint32_t width = 0, height = 0;
    bool busy = false, ready = false;
};
Copy g_copies[3];
std::uint64_t g_copy_order = 0;

bool display_async(const DisplaySource &src, std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) {
    post::drain();
    wgpuDevicePoll(g_device, false, nullptr);
    Copy *newest = nullptr;
    for (Copy &c : g_copies)
        if (c.ready && (!newest || c.order > newest->order)) newest = &c;
    if (newest) {
        const std::uint64_t bytes = static_cast<std::uint64_t>(newest->width) * newest->height * 4;
        const void *mapped = wgpuBufferGetConstMappedRange(newest->buffer, 0, bytes);
        if (mapped) {
            rgba.resize(static_cast<std::size_t>(newest->width) * newest->height);
            std::memcpy(rgba.data(), mapped, bytes);
            width = newest->width;
            height = newest->height;
        }
        for (Copy &c : g_copies)
            if (c.ready && c.order <= newest->order) {
                wgpuBufferUnmap(c.buffer);
                c.ready = c.busy = false;
            }
        if (!mapped) newest = nullptr;
    }
    Copy *slot = nullptr;
    for (Copy &c : g_copies)
        if (!c.busy) slot = &c;
    if (slot) {
        const std::uint64_t bytes = static_cast<std::uint64_t>(src.width) * src.height * g_scale * g_scale * 4;
        if (slot->size < bytes) {
            if (slot->buffer) wgpuBufferRelease(slot->buffer);
            slot->size = bytes;
            slot->buffer = make_buffer(bytes, WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst);
        }
        flush_all();
        const std::uint32_t param = display_params(src, 0);
        push_display(src, param);
        submit();
        post::drain(); // order display compute and its CPU handoff before the copy
        g_live_submissions.admit();
        WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
        wgpuCommandEncoderCopyBufferToBuffer(enc, g_scratch, 0, slot->buffer, 0, bytes);
        WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
        require_live_device();
        page_cache_admit();
        g_live_submissions.submit(cmd);
        wgpuCommandBufferRelease(cmd);
        wgpuCommandEncoderRelease(enc);
        slot->busy = true;
        slot->order = ++g_copy_order;
        slot->width = src.width * g_scale;
        slot->height = src.height * g_scale;
        WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
        cb.mode = WGPUCallbackMode_AllowProcessEvents;
        cb.callback = [](WGPUMapAsyncStatus status, WGPUStringView, void *copy, void *) {
            Copy &c = *static_cast<Copy *>(copy);
            if (status == WGPUMapAsyncStatus_Success) c.ready = true;
            else c.busy = false;
        };
        cb.userdata1 = slot;
        wgpuBufferMapAsync(slot->buffer, WGPUMapMode_Read, 0, bytes, cb);
    }
    return newest != nullptr;
}

bool display(const DisplaySource &src, std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) {
    flush_all();
    const std::uint32_t param = display_params(src, 0);
    push_display(src, param);
    submit();
    width = src.width * g_scale;
    height = src.height * g_scale;
    rgba.resize(static_cast<std::size_t>(width) * height);
    read_back(g_scratch, rgba.size() * 4, rgba.data());
    return true;
}

}


