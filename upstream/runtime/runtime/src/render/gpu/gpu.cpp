#include "at1_scene_epoch.hpp"
#include "at1_field_camera.hpp"
#include "sprite_texture_bounds.hpp"
#include "gpu.hpp"
#include "at1_surface_resources.hpp"
#include "ps2/at1_tail_trace.hpp"
#include "ps2/at1_hitch_history.hpp"
#include "ps2/at1_session_timing.hpp"
#include "ps2/at1_draw_trace.hpp"
#include "hwdraw.hpp"
#include "visual_scene_output.hpp"
#include "surface_worker.hpp"
#include "submission_turns.hpp"
#include "at1/visual_content.hpp"
#include "../../../../host/visual_clock.hpp"
#include "../../../../host/visual_timing.hpp"
#include "native_image_binding.hpp"
#include "at1_tim2_transfer.hpp"
#include "at1_display_resources.hpp"
#include "at1_native_capture.hpp"
#include "at1_projected_strip.hpp"
#include "native_capture_readback.hpp"
#include "capture_completion.hpp"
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
#include "at1_battle_numbers.hpp"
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

#include <at1/vulkan.h>
#include <at1/vulkan_upload_stream.hpp>
#include "present_capture.hpp"
#ifdef _WIN32
#include "vulkan_pipeline_cache.hpp"
#endif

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
#include <iterator>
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


namespace ps2::renderer::gpu {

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

// Current display composition and source-owned UI metadata. Continuous world
// state lives with its owners; this tuple contains no pair of finished scenes.
struct RetainedPicture {
    bool available = false, widescreen = false;
    ::at1::camera::AspectRatio aspect = ::at1::camera::classic_aspect;
    bool source_viewport_matches = true;
    at1::dialogue_scene::Receipt side_balloon;
    desktop_input::GeometryReceipt pointer_geometry;
    std::uint64_t frame = 0;
    std::uint64_t scanout_color = 0;
    std::uint64_t pointer_source = 0;
    std::uint64_t capture_frame = 0;
    host_presentation::Clock::time_point capture_deadline{};
    scene_source::Frame publication;
    session_timing::SourceReceipt timing;
    visual_state::CameraFrame cameras;
    native_video::BlitParams blit{};
    WindowPicture window;
} g_picture;
std::unique_ptr<SurfaceWorker> surface_worker;
std::unique_ptr<::at1::vulkan::UploadStream> visual_uploads;
// Atomic only for terminal device-loss retirement from the submit worker.
std::atomic<std::uint64_t> g_pending_present_source{0}, g_inflight_present_source{0};
std::atomic<bool> g_present_inflight{false};
void retire_pending_picture(std::uint64_t replacing = 0) {
    if (const auto source = g_pending_present_source.exchange(0)) {
        if (tail_trace::defer_slow_steps()) {
            const auto now=tail_trace::Clock::now();
            tail_trace::slow_journal().add("source-retire","retained",native_pointer_source_frame(source),replacing,0,now,now);
        }
        native_pointer_presented(source, false);
    }
}
using WindowReceipts=std::array<at1::window_ui::PresentTicket,2>;
// All metadata belongs to the submitted image. Ingest may replace g_picture
// several times before WSI returns the result of this particular submission.
struct DisplayReceipt {
    std::uint64_t visible{}, ack_source{}, output{}, epoch{}, content{}, index{};
    std::int64_t game_ns{};
    desktop_input::VisualCamera camera;
    WindowReceipts window;
    bool viewport_matches{};
    at1::dialogue_scene::Receipt side;
    desktop_input::GeometryReceipt geometry;
    SurfaceWorker::Clock::time_point begin{}, submitted{};
    std::int64_t thread_cpu_ns{-1};
    session_timing::SourceReceipt timing;
    VisualSceneOutput::Submission recording;
} display_receipt;

void acknowledge_present(const DisplayReceipt &image, bool success, const SurfaceWorker::Completion &completion) {
    if (!g_present_inflight.exchange(false)) return; // terminal loss and completion cannot both retire it
    const auto source=g_inflight_present_source.exchange(0);
    const bool shown=success && !completion.retired;
    if (const auto visible=image.visible; shown && visible) {
        desktop_input::pointer_bridge().shown_scene(
            native_pointer_source_timeline(visible),native_pointer_source_frame(visible),
            image.camera,image.viewport_matches ? image.geometry : desktop_input::GeometryReceipt{},1);
        // A tracked source publishes its image together with its ACK below.
        if (!image.ack_source) session_timing::session.image_visible(image.timing,completion.returned);
    }
    const auto scanout=native_pointer_source_frame(source);
    // A successful native Present still counts after suspension. Its revoked
    // source cannot produce a second ACK or publish stale image provenance.
    host_presentation::completed(success,shown ? scanout : 0,completion.returned);
    at1::window_ui::commit_presented(image.window,shown);
    auto side=image.side;
    if (!side.shown_at(scanout)) side={};
    if (source) native_pointer_presented(source,shown,image.viewport_matches,image.geometry);
    if (image.ack_source) session_timing::session.acknowledged(image.timing,shown,completion.returned);
    if (shown && source) hitch_history::observe(hitch_history::Counter::original_ack, scanout);
    if (shown && source && image.viewport_matches && side && tail_trace::includes(scanout)) {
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
}

enum Pipeline { kSceneDraw, kNativeUi, kPipelines };
const char *const kEntryPoints[kPipelines] = {"scene_draw", "scene_canvas"};

constexpr std::uint32_t kParamStride = 256;
constexpr std::uint32_t kPrimWords = 28;
constexpr std::uint32_t kSetupWords = hw::kSceneRasterWords;
constexpr std::uint32_t kMipWords = hw::kSceneMipWords;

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
// terminal flag and bounded diagnostics: no exception, Vulkan call or teardown.
std::atomic<bool> g_device_lost{false};
void on_device_lost(At1VkDevice , At1VkStringView message, void *) {
    g_device_lost.store(true, std::memory_order_release);
    const auto length = message.data ? (message.length == AT1_VK_STRLEN ? std::strlen(message.data) : message.length) : 0;
    std::fprintf(stderr, "[gpu] device lost: %.*s\n", int(std::min<std::size_t>(length, 2048)), message.data ? message.data : "");
}
[[noreturn]] void exit_failed_presentation() {
    fail_lost_presentation(); // no retained source or queued native attempt survives
    // The submit worker may be the owner here. Normal exit runs its own
    // atexit drain(), which would wait forever for this same busy worker.
    session_timing::write_terminal();
    std::fflush(stderr);
    std::_Exit(EXIT_FAILURE);
}
void require_live_device() {
    if (!g_device_lost.load(std::memory_order_acquire)) return;
    ::ps2::terminal_log::report("%s", "[gpu] terminal device loss: refusing further native GPU work (no renderer fallback)\n");
    exit_failed_presentation();
}

enum class SurfaceRecovery : unsigned { none, swapchain, surface };
std::atomic<SurfaceRecovery> g_surface_recovery{SurfaceRecovery::none};

bool surface_recovery_pending() {
    return g_surface_recovery.load(std::memory_order_acquire)!=SurfaceRecovery::none;
}
void request_surface_recovery(SurfaceRecovery request) {
    auto observed=g_surface_recovery.load(std::memory_order_relaxed);
    while (observed<request && !g_surface_recovery.compare_exchange_weak(
        observed,request,std::memory_order_release,std::memory_order_relaxed)) {}
}
void note_surface_acquire(unsigned status) {
    if (status==At1VkSurfaceGetCurrentTextureStatus_Lost)
        request_surface_recovery(SurfaceRecovery::surface);
    else if (status==At1VkSurfaceGetCurrentTextureStatus_Outdated ||
             status==At1VkSurfaceGetCurrentTextureStatus_Error ||
             status==At1VkSurfaceGetCurrentTextureStatus_SuccessSuboptimal)
        request_surface_recovery(SurfaceRecovery::swapchain);
}
bool require_presented(At1VkStatus status, const char *route, std::uint64_t frame) {
    require_live_device();
    if (status == At1VkStatus_Success) return true;
    if (status==At1VkStatus_Outdated || status==At1VkStatus_SurfaceLost) {
        // Present consumed this image. Retire this attempt negatively and let
        // the render owner recover after the submit worker releases its job.
        request_surface_recovery(status==At1VkStatus_SurfaceLost ?
            SurfaceRecovery::surface : SurfaceRecovery::swapchain);
        std::fprintf(stderr,"[gpu] surface recovery requested: route=%s frame=%llu status=%u\n",
            route,static_cast<unsigned long long>(frame),static_cast<unsigned>(status));
        return false;
    }
    ::ps2::terminal_log::report("[gpu] terminal surface present failure: route=%s frame=%llu status=%u; refusing further native GPU work\n",
        route, static_cast<unsigned long long>(frame), static_cast<unsigned>(status));
    exit_failed_presentation();
}

At1VkInstance g_instance = nullptr;
At1VkSurface g_surface = nullptr;
#ifdef _WIN32
bool g_save_vulkan_pipeline_cache = false;
#endif
present_capture::Capture g_present_capture; // same owner/handoff as the active swap-chain image
SurfaceTarget g_surface_target{};
At1VkSurfaceDescriptor g_native_surface_descriptor{};
std::vector<At1VkPresentMode> g_surface_modes;
At1VkTextureFormat g_surface_format = At1VkTextureFormat_Undefined;
At1VkPresentMode g_present_mode = At1VkPresentMode_Fifo;
int g_boot_present_request = 0;
std::uint32_t g_frame_latency = 0;  // pictures the swap chain may keep in flight; 0 = the library's default (2)
std::uint32_t g_surface_width = 0, g_surface_height = 0;
struct SurfacePrograms {
    At1VkTextureFormat format{};
    At1VkRenderPipeline blit{},native_size{},area{},window{},overlay{};
};
// Cache pipelines for formats actually used by this device. All formats use
// the same descriptor layouts so published window and overlay groups stay valid.
std::vector<SurfacePrograms> g_surface_programs;
struct SurfaceShader {
    At1VkShaderModule module{};
    At1VkPipelineLayout layout{};
};
SurfaceShader g_blit_shader,g_window_shader,g_overlay_shader;
At1VkRenderPipeline g_blit = nullptr, g_native_size_blit = nullptr, g_area_blit = nullptr;
At1VkSampler g_blit_sampler = nullptr;
At1VkBuffer g_blit_params = nullptr;
bool g_pc_scene = false;
At1VkDescriptorSetLayout g_blit_layout = nullptr;
struct ReleaseDescriptor {
    void operator()(At1VkDescriptorSet group) const { at1VkDescriptorSetRelease(group); }
};
struct RetainedSceneTexture {
    hw::SceneTexture texture;
    ::at1::vulkan_scene::VisualTarget::Lease source_recording;
    std::uint64_t content{};
    std::unique_ptr<std::remove_pointer_t<At1VkDescriptorSet>,ReleaseDescriptor> group;
} g_scene_texture;

// Kept private to the source FIFO until every command preceding its seal is
// recorded. Window output continues to own the previous complete publication.
struct PreparedSource {
    RetainedPicture picture;
    RetainedSceneTexture texture;
    std::optional<hw::VisualPublication> visual;
    std::uint64_t layout{};
};
std::optional<PreparedSource> prepared_source;
// The overlay (overlay.hpp): the quick menu's panel, drawn over the game's picture in the present pass with alpha blending. Its pixels
// sit in a storage buffer like everything else here (no texture: the same code on every native backend).
struct Overlay {
    At1VkRenderPipeline pipeline = nullptr;
    At1VkDescriptorSetLayout layout = nullptr;
    At1VkDescriptorSet group = nullptr;
    At1VkBuffer pixels = nullptr, rect = nullptr;
    std::uint64_t capacity = 0;  // bytes of `pixels`
    std::uint32_t x = 0, y = 0, width = 0, height = 0;
    std::uint64_t content_key{};
    bool on = false;
} g_overlay;
bool prepare_overlay_resources(std::uint64_t bytes);
struct WindowLayer {
    at1::window_ui::Packet packet;
    // Reused with byte/field-identical shown payloads. Source receipt changes
    // alone never create a visual change, and output never scans the atlas.
    std::uint64_t content_revision{};
    std::vector<std::uint64_t> quad_revisions;
    void update_quad_revisions(const at1::window_ui::Packet &next,const WindowLayer *shown,
                               std::uint64_t revision,std::size_t first=0) {
        quad_revisions.resize(next.draws.size(),revision);
        if (shown && shown->packet.space==next.space) {
            const auto &old=shown->packet;
            const auto count=std::min(old.draws.size(),next.draws.size());
            for (auto i=first;i<count;++i) {
                auto draw=next.draws[i];
                const auto offset=draw.offset;
                draw.offset=old.draws[i].offset;
                if (draw==old.draws[i] &&
                    (!draw.side || next.atlas.same_block(offset,old.atlas,draw.offset)))
                    quad_revisions[i]=shown->quad_revisions[i];
            }
        }
        content_revision=revision;
    }
    // Presentation tickets belong to a source frame; unchanged GPU data does not.
    struct Payload {
        At1VkDescriptorSet group=nullptr;
        At1VkBuffer surface=nullptr,draws=nullptr,atlas=nullptr;
        std::size_t draw_capacity{},atlas_capacity{};
        ~Payload() {
            if(group)at1VkDescriptorSetRelease(group);
            if(surface)at1VkBufferRelease(surface);
            if(draws)at1VkBufferRelease(draws);
            if(atlas)at1VkBufferRelease(atlas);
        }
    };
    std::shared_ptr<const Payload> gpu;

    // Visual recording and submission own these readers on the same thread.
    // Only their successful image submission can retire a recorded slot.
    // Vulkan command lists retain the resources, not the C++ Payload wrapper.
    class Pool {
        struct Slot {
            std::shared_ptr<Payload> payload;
            At1VkSubmissionIndex last_submit{};
            bool recorded{};
        };
        std::array<Slot,4> slots_{};
        static bool reusable(const Slot &slot,At1VkSubmissionIndex completed) {
            return slot.payload && slot.payload.use_count()==1 && !slot.recorded &&
                   slot.last_submit<=completed;
        }
    public:
        std::shared_ptr<Payload> acquire(std::size_t draws,std::size_t atlas,At1VkSubmissionIndex completed) {
            for(auto &slot:slots_)
                if(reusable(slot,completed) && slot.payload->draw_capacity>=draws &&
                   slot.payload->atlas_capacity>=atlas) return slot.payload;
            return {};
        }
        void remember(const std::shared_ptr<Payload> &payload,At1VkSubmissionIndex completed) {
            // Animated HUDs benefit from a small warm pool. Do not retain
            // multi-megabyte transient atlases indefinitely (32 MiB total).
            constexpr std::size_t limit=8u<<20;
            if(payload->draw_capacity>limit || payload->atlas_capacity>limit-payload->draw_capacity) return;
            for(auto &slot:slots_) if(!slot.payload) {slot={payload};return;}
            for(auto &slot:slots_) if(reusable(slot,completed)) {slot={payload};return;}
        }
        bool exclusive(const std::shared_ptr<const Payload> &payload) {
            for(const auto &slot:slots_) if(slot.payload.get()==payload.get())
                return !slot.recorded && payload.use_count()==2;
            return payload.use_count()==1;
        }
        void record(const Payload *payload) {
            for(auto &slot:slots_) if(slot.payload.get()==payload) {slot.recorded=true;return;}
        }
        void submitted(At1VkSubmissionIndex fence) {
            for(auto &slot:slots_) if(slot.recorded) {
                slot.last_submit=fence;slot.recorded=false;
            }
        }
        void clear() {
            slots_={};
        }
    };
};
at1::window_ui::Pictures<WindowLayer> g_window_pictures;
WindowLayer::Pool g_window_payload_pool;
std::uint64_t g_window_content_revision{};
At1VkRenderPipeline g_window_pipeline=nullptr;
At1VkDescriptorSetLayout g_window_layout=nullptr;
struct WindowDraw {
    std::uint64_t revision{};
    unsigned draws{},first_instance{};
    bool hud{};
    bool operator==(const WindowDraw &) const = default;
};
using WindowRect=at1::window_ui::FittedViewport;
WindowRect intersect_window(WindowRect a,WindowRect b) {
    const auto x=std::max(a.x,b.x),y=std::max(a.y,b.y);
    return {x,y,std::max(0,std::min(a.x+a.width,b.x+b.width)-x),
                std::max(0,std::min(a.y+a.height,b.y+b.height)-y)};
}
WindowRect unite_window(WindowRect a,WindowRect b) {
    if (!a.width || !a.height) return b;
    if (!b.width || !b.height) return a;
    const auto x=std::min(a.x,b.x),y=std::min(a.y,b.y);
    return {x,y,std::max(a.x+a.width,b.x+b.width)-x,std::max(a.y+a.height,b.y+b.height)-y};
}
struct WindowLayerPaint {
    struct Quad { std::uint64_t revision; WindowRect bounds; };
    std::vector<Quad> quads;
    WindowRect bounds{};
};
struct WindowPlan {
    native_video::SceneExtent drawable{};
    std::array<WindowDraw,3> draws{}; // carried base, HUD and modal
    std::array<const WindowLayer *,3> layers{};
    unsigned count{};
    WindowReceipts receipts{};
    std::uint64_t content{};
    WindowLayerPaint layer_paint(unsigned,const WindowRect &) const;
    void record(At1VkRenderPass,WindowRect,std::optional<WindowRect> clip={}) const;
};
WindowPlan plan_window_ui(const WindowPicture &,at1::window_ui::FittedViewport,native_video::SceneExtent);
std::uint32_t g_scale = 1;
int g_render_percent = 0; // nonzero only for output-driven primary startup with a drawable
std::uint32_t g_sharp_2d = 1;

bool g_discrete_adapter = false;
std::uint32_t g_vendor_id = 0;  // PCI vendor id of the chosen adapter (0x8086 Intel), 0 when unknown
At1VkDevice g_device = nullptr;
At1VkLimits g_video_limits = AT1_VK_LIMITS_INIT;
At1VkBuffer g_params = nullptr, g_data = nullptr;
std::uint64_t g_params_size = 0, g_data_size = 0;
At1VkDescriptorSetLayout g_layout = nullptr;
At1VkDescriptorSet g_group = nullptr;


// PS2_HITCH_LOG=<ms>: what the graphics chip was given between two pictures (commands and workgroups per kind, bytes of data), kept for the
// last few pictures, so a slow hand-over can say what the chip was busy with (the Intel driver has no timestamp queries here).
struct HitchWork {
    std::uint32_t commands[16] = {};
    std::uint64_t groups[16] = {};
    std::uint64_t arena_bytes = 0;
    std::uint32_t submits = 0;
};
HitchWork g_hitch_now;

// PS2_BATCH_LOG=1: once per frame, why the drawing batches ended (docs/speed.md, "The arena dip")
enum Why { kWhyKey, kWhySize, kWhyFlush, kWhys };
const char *const kWhyName[kWhys] = {"target", "size", "other"};
Why g_why = kWhyFlush;
std::uint32_t g_why_runs[kWhys] = {}, g_why_prims[kWhys] = {};
const bool g_batch_log = std::getenv("PS2_BATCH_LOG") != nullptr;
const unsigned long long g_batch_log_frame = std::getenv("PS2_BATCH_LOG") ? std::strtoull(std::getenv("PS2_BATCH_LOG"), nullptr, 10) : 0;  // >1: print every "drawn-under" end of that frame
// AT1_VULKAN_CPU_TRACE_FRAMES=<frames>: the drawing thread's time inside each kind of vulkan call (wall clock, so the waits show as waits), and the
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
    const char *v = std::getenv("AT1_VULKAN_CPU_TRACE_FRAMES");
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
void frame(std::uint64_t intervals) {
    if (!g_on) return;
    static bool warmed=false;
    g_frames+=intervals;
    if (g_frames < g_every) return;
    const auto count=std::exchange(g_frames,0);
    if (!warmed) {
        warmed=true;
        ticks_per_ns();
        restart();
        return;
    }
    const double f = static_cast<double>(count), wall = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - g_since).count() / f;
    const double thread = (ps2::hitch::thread_cpu_ms() - g_cpu_since) / f, rate = ticks_per_ns();
    double sum = 0, sum_cpu = 0;
    for (int k = 0; k < kKinds; ++k) {
        sum += static_cast<double>(g_ns[k]) / 1e6 / f;
        sum_cpu += kClocked[k] ? static_cast<double>(g_cpu[k]) / rate / 1e6 / f : static_cast<double>(g_ns[k]) / 1e6 / f;
    }
    std::fprintf(stderr, "[vulkan-time] %llu vblanks: %.2f ms a vblank, thread processor %.2f ms, in vulkan %.3f ms (processor %.3f), own work %.2f ms, %.1f submits, %.0f KiB written;",
                 static_cast<unsigned long long>(count), wall, thread, sum, sum_cpu, thread - sum_cpu, static_cast<double>(g_submits) / f, static_cast<double>(g_bytes) / 1024.0 / f);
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
inline void write(At1VkDevice device, At1VkBuffer buffer, std::uint64_t offset, const void *data, std::size_t size) {
    Scope s(kWrite);
    if (g_on) g_bytes += size;
    at1VkUploadBuffer(device, buffer, offset, data, size);
}
}  // namespace wt

// Scene operations retain their source-order position. Only the diagnostics
// consume per-pipeline totals after the recording has been submitted.
struct SourceCommands {
    std::uint32_t draws{},canvases{};
    std::uint64_t draw_groups{},canvas_groups{};
    std::uint32_t size() const noexcept { return draws+canvases; }
    bool empty() const noexcept { return draws==0 && canvases==0; }
    void add(Pipeline pipeline,std::uint32_t x,std::uint32_t y) {
        if (pipeline==kSceneDraw) ++draws;
        else ++canvases;
        if (ps2::hitch::on()) {
            const auto count=std::uint64_t(x)*y;
            if (pipeline==kSceneDraw) draw_groups+=count;
            else canvas_groups+=count;
        }
    }
} g_commands;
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

// These counts describe CPU admissions and uploads, not completed GPU work.
std::atomic<std::uint64_t> g_resident_hits{0},g_resident_cold{0},g_resident_host_bytes_skipped{0};

void resident_hit(std::size_t bytes) {
    g_resident_hits.fetch_add(1,std::memory_order_relaxed);
    g_resident_host_bytes_skipped.fetch_add(bytes,std::memory_order_relaxed);
}

using ResidentBuffer = hw::SceneReplacement::Buffer;

class LayeredInkAtlas {
    using Ink = at1::native_ui::Ink;
    struct Location {
        std::weak_ptr<const Ink> ink;
        std::uint32_t word;
    };
    struct Upload {
        ResidentBuffer target;
        std::shared_ptr<const Ink> ink;
        std::uint64_t byte;
    };
    ResidentBuffer current;
    std::uint64_t used{},capacity{};
    std::unordered_map<const Ink *,Location> locations;
    std::vector<Upload> pending;

    bool rotate(std::uint64_t required) {
        const auto limit=std::min(g_video_limits.maxBufferSize,g_video_limits.maxStorageBufferBindingSize);
        if(required>limit || required/4>UINT32_MAX)return false;
        At1VkBufferDescriptor desc=AT1_VK_BUFFER_DESCRIPTOR_INIT;
        desc.size=std::max(required,std::min<std::uint64_t>(2u<<20,limit)&~std::uint64_t(3));
        desc.usage=At1VkBufferUsage_Storage|At1VkBufferUsage_CopyDst;
        ResidentBuffer next(at1VkDeviceCreateBuffer(g_device,&desc),at1VkBufferRelease);
        if(!next)return false;
        // Never overwrite an offset already bound by another canvas. Cold
        // uploads retain the old page until queued, and its bind groups
        // retain it from recording through the last GPU read.
        current=std::move(next);capacity=desc.size;used=0;
        locations.clear();
        return true;
    }
public:
    ResidentBuffer resolve(at1::native_ui::InkStream &stream) {
        constexpr std::uint32_t missing=UINT32_MAX;
        std::array<std::uint32_t,at1::native_ui::max_ink_layers> offsets;
        std::uint64_t required=0,cold=0;
        for(std::size_t i=0;i<stream.payloads.size();++i) {
            const auto &ink=stream.payloads[i];
            const auto bytes=std::uint64_t(ink->samples.size())*4;
            required+=bytes;
            const auto found=locations.find(ink.get());
            if(found!=locations.end() && found->second.ink.lock()==ink) {
                offsets[i]=found->second.word;
            } else {
                offsets[i]=missing;
                cold+=bytes;
            }
        }
        if(!current || cold>capacity-used) {
            if(!rotate(required))return {};
            std::fill_n(offsets.begin(),stream.payloads.size(),missing);
        }
        for(std::size_t i=0;i<stream.payloads.size();++i) {
            const auto &ink=stream.payloads[i];
            const auto bytes=std::uint64_t(ink->samples.size())*4;
            if(offsets[i]!=missing) {
                resident_hit(bytes);
                continue;
            }
            const auto word=static_cast<std::uint32_t>(used/4);
            pending.push_back({current,ink,used});
            used+=bytes;
            locations.insert_or_assign(ink.get(),Location{ink,word});
            offsets[i]=word;
        }
        for(std::size_t at=stream.words[1]+4;at<stream.words.size();at+=8)
            stream.words[at]=offsets[stream.words[at]];
        return current;
    }

    void flush() {
        if(pending.empty())return;
        for(const auto &upload:pending) {
            const auto &samples=upload.ink->samples;
            wt::write(g_device,upload.target.get(),upload.byte,samples.data(),samples.size()*4);
        }
        g_resident_cold.fetch_add(pending.size(),std::memory_order_relaxed);
        pending.clear();
    }
} g_layered_ink;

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
// One ordered descriptor version. Submitted draws retain the sampled GPU
// generation independently of subsequent IMAGE and retirement operations.
::at1::display_resources::BandImage g_band_image;
void materialize_band_image();
bool is_band_image(const scene_source::ImageSource &key) {
    return key==scene_source::ImageSource{::at1::backdrop::descriptor,0,0};
}
std::map<owned_image::Texture::Key,std::weak_ptr<const owned_image::Texture>> g_image_bindings;
using PaletteViewKey=std::array<std::uint64_t,7>;
struct PaletteView {
    std::weak_ptr<const owned_image::Image> source;
    std::shared_ptr<const owned_image::Palette> palette;
};
// Palette selection prepares a value for a later draw. Its source revision,
// not the lifetime of that draw's temporary binding, owns the prepared view.
std::map<PaletteViewKey,PaletteView> g_palette_views;
unsigned g_image_publications{};
::at1::display_resources::Lease g_display_resources;
struct SurfaceReadback {
    std::uint64_t color_serial{};
    std::shared_ptr<const ::at1::display_resources::CapturePixels> rgb;
    unsigned first_tile{};
    std::weak_ptr<const hw::CapturedSceneColor> raster;
};
struct CaptureWork {
    const hw::CapturedSceneColor &image;
    SurfaceReadback &cached;
};
std::array<SurfaceReadback,2> g_surface_readbacks;
CaptureReadback g_capture_readback;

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

static constexpr const char *g_shader_backend = "vulkan";

// The submit worker owns the recorded encoder, including its sealed transfers.
// The producer can stage new FIFO resources while the worker issues this job.
namespace post {
struct VisualTurn {
    std::uint64_t output{},epoch{};
    std::int64_t game_ns{};
    SurfaceWorker::Clock::time_point begin{};
    bool reused{};
    SurfaceWorker *surface{};
};
struct Job {
    At1VkEncoder enc = nullptr;
    std::optional<VisualTurn> visual;
    std::shared_ptr<std::atomic_bool> scene_prefix;
    std::shared_ptr<CaptureReadback::Result> capture;
    std::uint64_t trace_frame = 0, trace_commands = 0;
    std::uint64_t frontier_frame = 0, frontier_serial = 0;
    const char *trace_route = "source-post";
    void (*render_wake)(){}; // captured before handing off this job

};
struct State {
    // Every queued encoder reserves one of the two existing GPU credits.
    static constexpr unsigned capacity=2;
    std::array<Job,capacity> handoffs;
    std::atomic<std::uint32_t> issued{},returned{};
    std::atomic<At1VkSubmissionIndex> previous_fence{};
    unsigned outstanding() const {
        return issued.load(std::memory_order_relaxed)-returned.load(std::memory_order_acquire);
    }
    std::atomic<std::uint64_t> ns{0}, jobs{0};  // the thread's time in jobs, for AT1_VULKAN_CPU_TRACE_FRAMES
};
State *g_state = nullptr;  // made at the first hand-over and never freed (a detached thread may still wait on it at exit)
void (*render_wake)(){}; // render owner only; copied into each native job
bool try_idle();
void drain();
native_video::BlitParams g_blit_written{};
bool g_blit_valid = false;
}  // namespace post

struct SpriteImageMaterial {
    scene_source::ImageSource image;
    scene_source::PaletteSource palette;
    owned_image::TextureLease texture;
    std::uint64_t surface{};
    std::uint32_t sample_u{};
    ::at1::display_resources::RasterBand raster_band{};
    bool operator==(const SpriteImageMaterial &) const = default;
};
struct Batch {
    Words prims;
    std::vector<hw::SceneMaterial> materials;
    SpriteImageMaterial last_source;
    // Optional source evidence for replacement selection. Scene consumers
    // receive only the effective material, even while the observer is armed.
    struct MaterialEvidence {
        at1::hd::Request request{}; // retains raw source selectors
        unsigned caption = ~0u;
    };
    std::vector<MaterialEvidence> material_evidence;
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
    bool any_mip = false;
    std::uint32_t setup_serial = 0; // the cache serial of the most recently admitted material
    std::uint64_t key = ~0ull;
    std::uint64_t color_resource{},depth_resource{};
    int minx = 1 << 30, miny = 1 << 30, maxx = -1, maxy = -1;
    std::uint32_t width{},height{},color_format{},depth_format{};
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

At1VkStringView view(const char *s) { return At1VkStringView{s, AT1_VK_STRLEN}; }

bool pass_timing_enabled() {
    static const bool enabled=[] {
        const auto *v=std::getenv("AT1_VK_PASS_TIMING");return v && std::strcmp(v,"1")==0;
    }();
    return enabled;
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

void dispatch_linear(Pipeline p, std::uint32_t items) {
    const std::uint32_t groups = (items + 63) / 64;
    if (!groups) return;
    g_commands.add(p,std::min(groups,1024u),(groups+1023)/1024);
}

constexpr std::uint32_t kCacheWords = 4u << 20;

struct CacheEntry {
    std::uint64_t key;
    std::uint32_t offset, words;
    std::size_t bytes;
    std::uint64_t used;
    std::weak_ptr<const at1::native_ui::HighGlyph> ink_owner{};
};

At1VkBuffer g_cache = nullptr;
std::vector<std::uint32_t> g_cache_copy;
std::deque<CacheEntry> g_cache_ring;
std::unordered_multimap<std::uint64_t, CacheEntry *> g_cache_index;
std::uint32_t g_cache_head = 0;
std::uint64_t g_serial = 1;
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
            wt::write(g_device, g_cache, r.lo, g_cache_copy.data() + r.lo / 4, r.hi - r.lo);
        }
        r = Range{};
    }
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
    // submit pin and forced a submit after almost every small image.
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

#include "at1_hd_gpu.inc"

bool scene_requires_mip_selection(std::span<const hw::SceneMaterial> materials) {
    for (const auto &material : materials) {
        const auto mip = material.mip_policy;
        if (!material.raster.textured() || !mip) continue;
        const auto mag = (mip >> 4) & 1u;
        if (mag != material.raster.magnifies_linearly()) return true;
        const auto k = (mip >> 16) & 0xfffu; // signed 7.4
        if ((mip & 1u) && (k == 0 || (k & 0x800u))) continue;
        const auto max_level = (mip >> 1) & 7u;
        const auto min = (mip >> 5) & 7u;
        if ((max_level != 0 && min >= 2) || mag != (min == 1 || min >= 4)) return true;
    }
    return false;
}

void reset_batch() {
    Batch &b = g_batch;
    b.prims.clear();
    b.portrait_count = 0;
    b.pointer_count=0;b.pointer_overflow=false;
    b.party_count = 0;
    b.actor_tip={};
    b.party_overflow = false;
    b.portrait_overflow = false;
    b.materials.clear();
    b.last_source = {};
    b.material_evidence.clear();
    b.any_mip = false;
    b.setup_serial = 0;
    b.key = ~0ull;
    b.minx = b.miny = 1 << 30;
    b.maxx = b.maxy = -1;
}

static bool scene_audit_includes(std::uint64_t frame);

static hw::SceneBatch scene_input(const Batch &b,const std::uint32_t *shapes,std::uint32_t count) {
    hw::scene_position(static_cast<std::uint32_t>(g_commands.size()));
    hw::SceneBatch result{};
    result.prims=shapes;result.prim_count=count;
    result.materials=b.materials;
    result.width=b.width;result.height=b.height;
    result.color_format=b.color_format;result.depth_format=b.depth_format;
    result.zte=b.zte;result.zwrite=b.zwrite;
    result.minx=b.minx;result.miny=b.miny;result.maxx=b.maxx;result.maxy=b.maxy;
    result.frame=render_source_frame();
    return result;
}

static void record_scene_input(const Batch &b,hw::SceneBatch batch) {
    batch.input_source=ps2::renderer::input_source_frame();
    batch.color_resource=b.color_resource;batch.depth_resource=b.depth_resource;
    batch.audit_wide=batch.wide_only && scene_audit_includes(batch.frame);
    const bool mip_selection=b.any_mip && scene_requires_mip_selection(b.materials);
    hw::scene_batch(batch,mip_selection);
}

void flush_batch() {
    Batch &b = g_batch;
    if (b.prims.empty()) {
        b.key = ~0ull;
        return;
    }
    const auto prims = static_cast<std::uint32_t>(b.prims.size() / kPrimWords);
    if (g_pc_scene) {
        plan_hd(prims);
        auto lb=scene_input(b,b.prims.data(),prims);
        lb.portraits={b.portraits.data(),b.portrait_count};
        lb.portrait_ordinals_valid=!b.portrait_overflow;
        lb.pointer_parts={b.pointer_parts.data(),b.pointer_count};
        lb.pointer_ordinals_valid=!b.pointer_overflow;
        lb.party={b.party.data(),b.party_count};
        lb.party_ordinals_valid=!b.party_overflow;
        if (b.actor_tip.serial) {
            lb.actor_tip_ordinal=b.actor_tip.ordinal;
            lb.actor_tip_source=b.actor_tip.source;
            lb.actor_tip_serial=b.actor_tip.serial;
            lb.actor_tip_slot=b.actor_tip.slot;
        }
        record_scene_input(b,lb);
    }
    if (g_batch_log) {
        if (g_batch_log_frame > 1 && render_source_frame() == g_batch_log_frame) std::fprintf(stderr, "[break] %s %u\n", kWhyName[g_why], prims);
        ++g_why_runs[g_why];
        g_why_prims[g_why] += prims;
        g_why = kWhyFlush;
    }
    // Retain the command frontier used by the ordered native scene and diagnostics.
    g_commands.add(kSceneDraw,std::min(prims,1024u),(prims+1023)/1024);
    reset_batch();
}

// The ranges are made again only when the batch's box grew; the check is inlined, as draw() asks for every textured shape.
void emit_all() {
    flush_batch();
}

void submit();

void flush_all() {
    emit_all();
}

void on_error(At1VkDevice , At1VkErrorType type, At1VkStringView message, void *) {
    const auto bytes = message.data ? (message.length == AT1_VK_STRLEN ? std::strlen(message.data) : message.length) : 0;
    ::ps2::terminal_log::report("[gpu] fatal error %d: %.*s\n", static_cast<int>(type), static_cast<int>(std::min<std::size_t>(bytes, 2048)), message.data ? message.data : "");
    // The native callback can run during a queue call while the game/submit
    // threads still own their data. Neither re-enter the renderer nor run
    // process-wide atexit/destructors on those live owners.
    session_timing::write_terminal();
    std::fflush(stderr);
    std::_Exit(EXIT_FAILURE);
}

void wait_for_readback(At1VkSubmissionIndex producing) {
    if (!producing)throw std::logic_error("Native readback has no producing submission");
    if (at1VkDeviceGetCompletedSubmissionIndex(g_device)>=producing)return;
    at1VkDevicePoll(g_device,true,&producing);
    require_live_device();
    if (at1VkDeviceGetCompletedSubmissionIndex(g_device)<producing)
        throw std::runtime_error("Native readback fence did not reach its producing submission");
}

// Observe native owners without changing submission or presentation scheduling.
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
    hitch_history::Scope history{names[phase], route, frame, commands, queued};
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
// admits live work before submitting or handing a slot to the single post
// worker. The next owner drains before reusing queue or CPU bookkeeping.
struct LiveSubmissions {
    static constexpr unsigned limit = post::State::capacity, capture_limit = 1;

    std::array<At1VkSubmissionIndex, limit> fences{};
    At1VkSubmissionIndex last{}, completed{};
    std::uint64_t epoch{};
    unsigned size = 0, next = 0;
    std::atomic<std::uint64_t> waits{0}, partial_retirements{0};
    CaptureCompletionQueue<CaptureReadback::Result> captures;
    void service_captures() {
        g_capture_readback.retire_released();
        hw::retire_world_uv_releases();
        captures.service([](std::uint64_t target) {
            const auto completed=at1VkDeviceObserveCompletedPrefix(g_device,target);
            require_live_device();
            return completed;
        });
    }
    void capture_submitted(At1VkSubmissionIndex fence,const std::shared_ptr<CaptureReadback::Result> &capture) {
        capture->submitted.set_value(fence);
        captures.track(fence,capture);
    }

    void bind_queue() {
        g_window_payload_pool.clear();
        captures.clear();
        ++epoch;
        size=next=0;
        last=completed=0;
    }

    void retire_through(At1VkSubmissionIndex index) {
        // A successful completion for this queue also completes its prefix.
        if (index<=completed || index>last) return;
        completed=index;
        while (size && fences[(next+limit-size)%limit]<=completed) --size;
    }

    void collect() {
        // Vulkan already owns the fence and observes it during the existing
        // polls. Reuse that completed prefix without another callback ring,
        // callback allocation or GPU query for every renderer submission.
        const auto done=std::min(last,at1VkDeviceGetCompletedSubmissionIndex(g_device));
        if (done>completed && done<last) partial_retirements.fetch_add(1,std::memory_order_relaxed);
        retire_through(done);
        service_captures();
    }

    bool available() {
        require_live_device();
        const auto budget = g_present_capture.armed() ? capture_limit : limit;
        if (size >= budget) {
            collect();
            if (size >= budget) poll();
        }
        return size < budget;
    }

    void admit(const char *route = "gpu", std::uint64_t frame = 0) {
        if (available()) return;
        const auto budget = g_present_capture.armed() ? capture_limit : limit;
        while (size >= budget) {
            const LiveStep step{LiveStep::fence, route, frame, 0, size};
            const auto oldest = fences[(next + limit - size) % limit];
            hitch_history::mark("wait-for-submission", route, frame, oldest, epoch);
            at1VkDevicePoll(g_device, true, &oldest);
            require_live_device();
            collect();
            waits.fetch_add(1, std::memory_order_relaxed);
            if (step.tail.begin != tail_trace::Clock::time_point{})
                tail_trace::event("oldest-fence-index",frame,oldest,epoch,step.tail.begin,tail_trace::Clock::now());
        }
    }

    At1VkSubmissionIndex submit(At1VkCommandBuffer cmd, const char *route = "gpu", std::uint64_t frame = 0,
                              std::uint64_t commands = 0, SurfaceWorker *surface=nullptr) {
        if (!cmd) {
            ::ps2::terminal_log::report("[gpu] Vulkan renderer recording failed: route=%s frame=%llu\n", route,
                static_cast<unsigned long long>(frame));
            exit_failed_presentation();
        }
        return submit(std::span(&cmd,1),route,frame,commands,surface);
    }
    At1VkSubmissionIndex submit(std::span<const At1VkCommandBuffer> batch, const char *route, std::uint64_t frame,
                              std::uint64_t commands = 0, SurfaceWorker *surface=nullptr) {
        // Vulkan owns the submission fence. An error may have executed part of
        // the batch, so it cannot be retried or acknowledged as a picture.
        const LiveStep step{LiveStep::queue, route, frame, commands, size};
        const auto fence = surface ? at1VkSubmitWithAdmission(g_device,batch.size(),batch.data(),SurfaceWorker::admitted,surface) :
            at1VkSubmit(g_device,batch.size(),batch.data());
        hitch_history::mark("submission-index", route, frame, fence, epoch);
        require_live_device(); // a returned submit may have reported terminal loss via its callback
        if (!fence) {
            ::ps2::terminal_log::report("[gpu] Vulkan renderer submission failed: route=%s frame=%llu\n", route,
                static_cast<unsigned long long>(frame));
            exit_failed_presentation();
        }
        if (step.tail.begin != tail_trace::Clock::time_point{})
            tail_trace::event("submission-index",frame,fence,epoch,step.tail.begin,tail_trace::Clock::now());
        if (tail_trace::range().first) [[unlikely]] draw_trace::pending().submit(g_device,fence,batch);
        last=fence;
        fences[next] = fence;
        next = (next + 1) % limit;
        ++size;
        collect();
        return fence;
    }
    void poll() {
        at1VkDevicePoll(g_device, false, nullptr);
        require_live_device();
        collect();
    }
} g_live_submissions;

SubmissionTurns submission_turns;
bool can_record(SubmissionTurns::Work work) {
    unsigned free=0;
    const auto limit=g_present_capture.armed() ? LiveSubmissions::capture_limit : LiveSubmissions::limit;
    const auto queued=post::g_state ? post::g_state->outstanding() : 0;
    if (!queued) {
        if (g_live_submissions.available()) free=limit-g_live_submissions.size;
    } else if (queued<limit) {
        // The active command owns one credit. The preceding native fence
        // is the only other possible owner, even if recording has stalled.
        const auto previous=post::g_state->previous_fence.load(std::memory_order_acquire);
        if (at1VkDeviceObserveCompletedPrefix(g_device,previous)==previous)
            free=limit-queued;
    }
    return submission_turns.admit(work,free);
}

namespace post {

// The render owner publishes picture parameters before recording the reader.
// Reuse the exact queued uniform; compute-only submissions never consume it.
void write_picture_uniform(const native_video::BlitParams &params) {
    if (g_blit_valid && g_blit_written == params) return;
    const auto uniform = native_video::blit_uniform(params);
    wt::write(g_device, g_blit_params, 0, &uniform, sizeof uniform);
    g_blit_written = params;
    g_blit_valid = true;
}

void run(Job &j) {
    const hitch_history::Scope job("submit-owner", j.trace_route, j.trace_frame, j.trace_commands);
    require_live_device();
    const auto from = wt::g_on ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};


    const auto frontier_begin = j.frontier_frame ? tail_trace::Clock::now() : tail_trace::Clock::time_point{};
    const bool measure_recording=j.visual && host_presentation::visual_journal();
    const auto cpu_begin=measure_recording ? hitch::thread_cpu_ms() : -1.;
    At1VkCommandBuffer cmd;
    {
        const LiveStep step{LiveStep::finish, j.trace_route, j.trace_frame, j.trace_commands, g_live_submissions.size};
        cmd=draw_trace::finish(j.enc);
    }
    const auto cpu_end=measure_recording ? hitch::thread_cpu_ms() : -1.;
    require_live_device();
    const auto frontier_queue = j.frontier_frame ? tail_trace::Clock::now() : tail_trace::Clock::time_point{};
    g_live_submissions.collect();
    const auto index=g_live_submissions.submit(cmd,j.trace_route,j.trace_frame,j.trace_commands,
        j.visual ? j.visual->surface : nullptr);
    if(j.capture)g_live_submissions.capture_submitted(index,std::exchange(j.capture,{}));
    if (const auto visual=std::exchange(j.visual,std::nullopt)) {
        const auto submitted=SurfaceWorker::Clock::now();
        visual->surface->accepted(submitted,cpu_begin>0. && cpu_end>=cpu_begin
            ? static_cast<std::int64_t>((cpu_end-cpu_begin)*1e6) : -1);
        session_timing::session.rendered(visual->output,visual->epoch,visual->begin,submitted);
        session_timing::session.phase({"visual-record-submit","graphics",j.trace_frame,visual->epoch,
            std::uint64_t(std::max<std::int64_t>(0,visual->game_ns)),visual->begin,submitted});
        static const bool queue_timing=[] {
            const auto *v=std::getenv("AT1_VK_QUEUE_TIMING");return v && std::strcmp(v,"1")==0;
        }();
        if(queue_timing)std::fprintf(stderr,"[visual-gpu-submit] output=%llu submit=%llu game_ns=%lld epoch=%llu scene_reused=%u\n",
            static_cast<unsigned long long>(visual->output),static_cast<unsigned long long>(index),
            static_cast<long long>(visual->game_ns),static_cast<unsigned long long>(visual->epoch),unsigned(visual->reused));
    }
    if (j.scene_prefix) {
        j.scene_prefix->store(true,std::memory_order_release);
        j.scene_prefix.reset();
    }
    const auto frontier_end = j.frontier_frame ? tail_trace::Clock::now() : tail_trace::Clock::time_point{};

    at1VkCommandBufferRelease(cmd);
    if (j.enc) at1VkEncoderRelease(j.enc);

    g_live_submissions.poll();
    j.enc = nullptr;
    if (j.frontier_frame) {
        const auto ns=[](auto d) { return static_cast<long long>(std::chrono::duration_cast<std::chrono::nanoseconds>(d).count()); };
        std::fprintf(stderr,"[at1-gpu-frontier-post] frame=%llu serial=%llu begin=%lld end=%lld finish_ns=%lld queue_ns=%lld\n",
            static_cast<unsigned long long>(j.frontier_frame),static_cast<unsigned long long>(j.frontier_serial),
            ns(frontier_begin.time_since_epoch()),ns(frontier_end.time_since_epoch()),
            ns(frontier_queue-frontier_begin),ns(frontier_end-frontier_queue));
        j.frontier_frame=j.frontier_serial=0;
    }
    if (wt::g_on) {
        const auto elapsed=std::chrono::steady_clock::now()-from;
        g_state->ns.fetch_add(std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count(),
                              std::memory_order_relaxed);
        g_state->jobs.fetch_add(1,std::memory_order_relaxed);
    }
}

#ifdef _WIN32
extern "C" __declspec(dllimport) void *__stdcall GetModuleHandleW(const wchar_t *name);
extern "C" __declspec(dllimport) void *__stdcall GetCurrentThread();
extern "C" __declspec(dllimport) void *__stdcall GetProcAddress(void *module, const char *name);
#endif
#ifdef _WIN32
// Same synchronization import used by the native render and VU queues.
extern "C" __declspec(dllimport) int __stdcall WaitOnAddress(volatile void *, void *, std::size_t, unsigned long);
extern "C" __declspec(dllimport) void __stdcall WakeByAddressSingle(void *);
#endif
void wait_for_owner(std::atomic<std::uint32_t> &signal,std::uint32_t old) {
#ifdef _WIN32
    static_assert(std::atomic<std::uint32_t>::is_always_lock_free && sizeof(signal)==sizeof(old));
    WaitOnAddress(&signal,&old,sizeof(old),0xfffffffful);
#else
    signal.wait(old,std::memory_order_acquire);
#endif
}
void wake_owner(std::atomic<std::uint32_t> &signal) {
#ifdef _WIN32
    WakeByAddressSingle(&signal);
#else
    signal.notify_one();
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
    std::uint32_t cursor=0;
    for (;;) {
        while (cursor==g_state->issued.load(std::memory_order_acquire))
            wait_for_owner(g_state->issued,cursor);
        auto &job=g_state->handoffs[cursor%State::capacity];
        run(job);
        const auto notify=job.render_wake;
        g_state->previous_fence.store(g_live_submissions.last,std::memory_order_release);
        g_state->returned.store(++cursor,std::memory_order_release);
        wake_owner(g_state->returned);
        if (notify) notify();
    }
}

bool try_idle() { return !g_state || !g_state->outstanding(); }

void drain() {
    if (try_idle()) return;
    wt::Scope s(wt::kDrain);
    const auto target=g_state->issued.load(std::memory_order_relaxed);
    const auto &last=g_state->handoffs[(target-1)%State::capacity];
    const tail_trace::Scope tail("worker-drain",tail_trace::source_frame,last.trace_frame,last.trace_commands);
    const LiveStep step{LiveStep::drain,last.trace_route,last.trace_frame,last.trace_commands,0};
    auto returned=g_state->returned.load(std::memory_order_acquire);
    while (returned!=target) {
        wait_for_owner(g_state->returned,returned);
        returned=g_state->returned.load(std::memory_order_acquire);
    }
}

// The sole producer has already admitted a credit for this encoder.
Job &slot() {
    if (!g_state) {
        g_state = new State;
        std::thread(loop).detach();
        std::atexit([] { drain(); });
    }
    if (g_state->outstanding()>=State::capacity)
        throw std::logic_error("native submit handoff exceeded its admitted GPU credits");
    return g_state->handoffs[g_state->issued.load(std::memory_order_relaxed)%State::capacity];
}

void go() {
    auto &job=slot();
    if (!at1VkEncoderSealPendingUploads(job.enc)) {
        ::ps2::terminal_log::report("[gpu] Cannot seal Vulkan uploads: route=%s frame=%llu\n",
            job.trace_route,static_cast<unsigned long long>(job.trace_frame));
        exit_failed_presentation();
    }
    job.render_wake=render_wake;
    if (try_idle()) g_state->previous_fence.store(g_live_submissions.last,std::memory_order_release);
    g_state->issued.fetch_add(1,std::memory_order_release);
    wake_owner(g_state->issued);
}
void submit_visual(At1VkEncoder encoder,std::uint64_t frame,VisualTurn visual) {
    auto &job=slot();
    job.visual=visual;
    job.enc=encoder;
    job.trace_route="visual";
    job.trace_frame=frame;
    job.trace_commands=0;
    go();
}
}  // namespace post

bool wt::post_totals(std::uint64_t &ns, std::uint64_t &jobs) {
    if (!post::g_state) return false;
    ns = post::g_state->ns.load(std::memory_order_relaxed);
    jobs = post::g_state->jobs.load(std::memory_order_relaxed);
    return true;
}

At1VkBuffer make_buffer(std::uint64_t size, At1VkBufferUsage usage) {
    if (size > g_video_limits.maxBufferSize || ((usage & At1VkBufferUsage_Storage) && size > g_video_limits.maxStorageBufferBindingSize)) {
        std::fprintf(stderr, "[video] buffer %llu bytes exceeds device bounds (storage %llu, buffer %llu); reduce output resolution or workload\n",
                     static_cast<unsigned long long>(size), static_cast<unsigned long long>(g_video_limits.maxStorageBufferBindingSize),
                     static_cast<unsigned long long>(g_video_limits.maxBufferSize));
        initialization_failure("GPU buffer exceeds device limits; reduce the output resolution");
    }
    At1VkBufferDescriptor d = AT1_VK_BUFFER_DESCRIPTOR_INIT;
    d.size = size;
    d.usage = usage;
    At1VkBuffer buffer = at1VkDeviceCreateBuffer(g_device, &d);
    if (!buffer) {
        std::fprintf(stderr, "[video] GPU buffer allocation failed (%llu bytes); reduce output resolution\n", static_cast<unsigned long long>(size));
        initialization_failure("GPU buffer allocation failed; reduce the output resolution");
    }
    return buffer;
}

At1VkDescriptorSet make_group(At1VkBuffer params, At1VkBuffer data) {
    At1VkDescriptorSetEntry entries[3]{AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_ENTRY_INIT};
    entries[0].binding=2;entries[0].buffer=params;entries[0].size=kParamStride;
    entries[1].binding=3;entries[1].buffer=data;entries[1].size=AT1_VK_WHOLE_SIZE;
    At1VkDescriptorSetDescriptor descriptor=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
    entries[2].binding=6;entries[2].buffer=g_cache;entries[2].size=AT1_VK_WHOLE_SIZE;
    descriptor.layout=g_layout;descriptor.entryCount=3;descriptor.entries=entries;
    return at1VkDeviceCreateDescriptorSet(g_device,&descriptor);
}

void rebuild_group() {
    if (g_group) at1VkDescriptorSetRelease(g_group);
    g_group = make_group(g_params, g_data);
}

// Stage shader-readable source and material data. Native shape inputs are CPU-only.
void upload_data() {
    if(!g_arena.empty())wt::write(g_device,g_data,0,g_arena.data(),g_arena.size()*4);
}

void ensure_capacity() {
    bool changed = false;
    const std::uint64_t data_bytes = std::max<std::uint64_t>(g_arena.size() * 4, 16);
    if (data_bytes > g_data_size) {
        if (g_data) at1VkBufferRelease(g_data);
        g_data_size = std::max<std::uint64_t>(g_data_size * 2, (data_bytes + (4u << 20) - 1) & ~((4ull << 20) - 1));
        g_data = make_buffer(g_data_size, At1VkBufferUsage_Storage | At1VkBufferUsage_CopyDst);
        changed = true;
    }
    const std::uint64_t param_bytes = std::max<std::uint64_t>(g_param_records.size(), 1) * kParamStride;
    if (param_bytes > g_params_size) {
        if (g_params) at1VkBufferRelease(g_params);
        g_params_size = std::max<std::uint64_t>(g_params_size * 2, std::max<std::uint64_t>(param_bytes, 64 * 1024));
        g_params = make_buffer(g_params_size, At1VkBufferUsage_Uniform | At1VkBufferUsage_CopyDst);
        changed = true;
    }
    if (changed || !g_group) rebuild_group();
}

At1VkDescriptorSet make_blit_group(At1VkTexture texture) {
    if (!texture) return nullptr;
    At1VkDescriptorSetEntry entries[]{AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,
                                      AT1_VK_DESCRIPTOR_SET_ENTRY_INIT};
    entries[0].binding=0;entries[0].sampler=g_blit_sampler;
    entries[1].binding=1;entries[1].buffer=g_blit_params;entries[1].size=sizeof(native_video::BlitUniform);
    entries[2].binding=2;entries[2].textureView=texture;
    auto descriptor=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
    descriptor.layout=g_blit_layout;descriptor.entryCount=std::size(entries);descriptor.entries=entries;
    return at1VkDeviceCreateDescriptorSet(g_device,&descriptor);
}

namespace visual {
std::unique_ptr<VisualSceneOutput> output;
host_presentation::VisualClock clock;
ps2::visual_state::SceneSampler scene_sampler;
std::optional<std::int64_t> fixed_scene_time;
std::uint64_t rendered{}, shown{}, reused_scene{};
// A slot's serial identifies a completed scene recording. The window shader
// also depends on the fitted rectangle and sampling mode. Issue a new tag
// whenever either operand changes, even when a scene image is reused.
struct BlitIdentity {
    std::uint64_t paint{};
    native_video::BlitParams params{};
    unsigned width{},height{};
    std::array<WindowDraw,3> layers{};
    bool discrete{},submitted_paint{};
    bool operator==(const BlitIdentity &) const = default;
};
using PaintRect=native_video::PixelRect;
using RepaintRegion=native_video::RepaintRegion;
struct WindowPaint {
    BlitIdentity identity;
    std::uint64_t tag{}, scene_parent{};
    PaintRect scene_delta{};
    std::optional<PaintRect> nonblack;
    bool fitted_only{};
    std::array<WindowLayerPaint,3> layers{};
};
std::array<WindowPaint,8> recent_paints{};
std::uint64_t paints_issued{};
const WindowPaint *window_paint(std::uint64_t tag) {
    if (!tag) return nullptr;
    const auto &paint=recent_paints[(tag-1)%recent_paints.size()];
    return paint.tag==tag ? &paint : nullptr;
}
bool same_scene_chart(const BlitIdentity &a,const BlitIdentity &b) {
    return !a.discrete && !b.discrete && a.width==b.width && a.height==b.height && a.params==b.params;
}
// Recover only the scene damage; HUD differences are computed independently
// from the actual old and new window paints, even across intervening HUDs.
std::optional<PaintRect> damage_from_parent(const WindowPaint *next,const WindowPaint *old) {
    if (old->identity.paint>=next->identity.paint) return {};
    WindowRect combined{};
    for (std::size_t hops=0;hops<recent_paints.size();++hops) {
        const auto parent=next->scene_parent;
        if (!parent || parent>=next->identity.paint || parent<old->identity.paint) return {};
        const auto &[x,y,w,h]=next->scene_delta;
        combined=unite_window(combined,{int(x),int(y),int(w),int(h)});
        if (parent==old->identity.paint)
            return PaintRect{unsigned(combined.x),unsigned(combined.y),unsigned(combined.width),unsigned(combined.height)};
        const auto found=std::find_if(recent_paints.begin(),recent_paints.end(),[&](const auto &candidate) {
            return candidate.tag && candidate.identity.paint==parent && candidate.scene_parent &&
                   same_scene_chart(candidate.identity,old->identity);
        });
        if (found==recent_paints.end()) return {};
        next=&*found;
    }
    return {};
}
std::optional<PaintRect> damage_since(std::uint64_t current,std::uint64_t acquired) {
    const auto *old=window_paint(acquired),*next=window_paint(current);
    if (!old || !next || !same_scene_chart(old->identity,next->identity)) return {};
    if (auto delta=damage_from_parent(next,old)) return delta;
    // Independent visual targets can cover different pixels. The source
    // proves both backgrounds black outside the union, even without ancestry.
    if (!old->nonblack || !next->nonblack) return {};
    const auto &[ax,ay,aw,ah]=*old->nonblack;
    const auto &[bx,by,bw,bh]=*next->nonblack;
    const auto combined=unite_window({int(ax),int(ay),int(aw),int(ah)},{int(bx),int(by),int(bw),int(bh)});
    return PaintRect{unsigned(combined.x),unsigned(combined.y),unsigned(combined.width),unsigned(combined.height)};
}
std::optional<PaintRect> changed_window_layers(std::uint64_t previous,std::uint64_t current,
        WindowRect viewport,std::uint64_t scene_base=0,
        RepaintRegion scene_damage={}) {
    const auto *a=window_paint(previous),*b=window_paint(current);
    if (!a || !b) return {};
    const auto &old=a->identity,&next=b->identity;
    if (old.discrete!=next.discrete || old.submitted_paint!=next.submitted_paint || old.params!=next.params ||
        old.width!=next.width || old.height!=next.height) return {};
    WindowRect changed{};
    if (old.paint!=next.paint) {
        if (old.discrete || !scene_base || old.paint!=scene_base || !scene_damage.bounded()) return {};
        const auto &[x,y,w,h]=scene_damage.rect;
        changed={int(x),int(y),int(w),int(h)};
    }
    for (unsigned i=0;i<next.layers.size();++i) {
        if (old.layers[i]==next.layers[i]) continue;
        const auto &before=a->layers[i],&after=b->layers[i];
        if (old.layers[i].hud!=next.layers[i].hud ||
            old.layers[i].first_instance!=next.layers[i].first_instance ||
            before.quads.size()!=after.quads.size()) {
            changed=unite_window(changed,unite_window(before.bounds,after.bounds));
            continue;
        }
        // Shader order is significant for overlapping transparent siblings.
        // A revision travels only down the same ordinal of a shown layer.
        for (std::size_t j=0;j<after.quads.size();++j) {
            if (before.quads[j].revision!=after.quads[j].revision)
                changed=unite_window(changed,unite_window(before.quads[j].bounds,after.quads[j].bounds));
        }
    }
    // The scene triangle restores the old HUD underneath its new one. A
    // modal extending into the black bars needs the ordinary attachment clear.
    if (!changed.width || !changed.height || changed.x<viewport.x || changed.y<viewport.y ||
        changed.x+changed.width>viewport.x+viewport.width || changed.y+changed.height>viewport.y+viewport.height ||
        (changed.width==viewport.width && changed.height==viewport.height)) return {};
    return PaintRect{unsigned(changed.x),unsigned(changed.y),unsigned(changed.width),unsigned(changed.height)};
}
std::uint64_t blit_tag(const VisualSceneOutput::Slot *slot,const native_video::BlitParams &params,const WindowPlan &window,
                       std::optional<std::array<unsigned,4>> black_bounds={}) {
    if(g_overlay.on || !window.content || (!slot && !g_scene_texture.texture.color_serial))return 0;
    // Remember a few completed paints: alternating native display banks can
    // return while the matching pixels still occupy an acquired image.
    auto &recent=recent_paints;
    auto &issued=paints_issued;
    const auto find=[&](const BlitIdentity &identity) -> std::uint64_t {
        for (std::size_t i=0;i<std::min<std::uint64_t>(recent.size(),issued);++i) {
            const auto &paint=recent[(issued-1-i)%recent.size()];
            if (paint.identity==identity) return paint.tag;
        }
        return 0;
    };
    // Acquiring writable access to a source bank can publish a new World
    // recipe without drawing into the discrete color plane. Only an actual
    // Vulkan writer replaces those pixels. A queued writer leaves the
    // immutable source lease as the conservative identity for this output.
    const auto submitted=slot ? 0 : at1VkTextureDisplayPaint(g_scene_texture.texture.color);
    BlitIdentity current{slot ? slot->paint_serial : submitted ? submitted : g_scene_texture.texture.color_serial,
        params,window.drawable.width,window.drawable.height,window.draws,!slot,bool(submitted)};
    auto tag=find(current);
    if (!tag) {
        tag=issued+1;
        auto &paint=recent[issued%recent.size()];
        paint={current,tag};
        if (black_bounds) {
            const auto box=PaintRect::from_array(*black_bounds);
            if (box.inside(params.source_width,params.source_height)) paint.nonblack=box;
        }
        if (slot && slot->changed_pixels && slot->base_paint_serial && slot->target &&
            slot->target->layout().width==params.source_width && slot->target->layout().height==params.source_height) {
            const auto box=PaintRect::from_array(*slot->changed_pixels);
            if (box.inside(params.source_width,params.source_height)) {
                paint.scene_parent=slot->base_paint_serial;
                paint.scene_delta=box;
            }
        }
        const WindowRect rect{int((window.drawable.width-params.target_width)/2),int((window.drawable.height-params.target_height)/2),
                              int(params.target_width),int(params.target_height)};
        paint.fitted_only=std::ranges::all_of(window.draws,[](const auto &draw) {
            return !draw.draws || draw.hud;
        });
        for (unsigned i=0;i<window.count;++i) paint.layers[i]=window.layer_paint(i,rect);
        issued=tag;
    }
    return tag;
}
// The centered aperture is the only region ever painted by a fitted HUD
// and its background. A modal layer or an overlay can also paint the bars.
bool retained_black_bars(std::uint64_t current,std::uint64_t acquired) {
    if (!current || !acquired)return false;
    const auto &now=recent_paints[(current-1)%recent_paints.size()];
    const auto &old=recent_paints[(acquired-1)%recent_paints.size()];
    return now.tag==current && old.tag==acquired && now.fitted_only && old.fitted_only &&
        now.identity.width==old.identity.width && now.identity.height==old.identity.height &&
        now.identity.params.target_width==old.identity.params.target_width &&
        now.identity.params.target_height==old.identity.params.target_height;
}
using Fence=::at1::vulkan_scene::VisualFence;
Fence completed() {
    return {g_live_submissions.epoch,at1VkDeviceGetCompletedSubmissionIndex(g_device)};
}
void reset() {
    if (output) output->reset();
    fixed_scene_time.reset();
    clock.reset();
    scene_sampler.reset();
}
void publish(std::optional<hw::VisualPublication> publication) {
    auto &source=g_scene_texture.texture;
    if(scene_trace::observing())
        scene_trace::graphics(scene_trace::Stage::source_scene,
            {scene_trace::ns(g_picture.publication.time_ns),g_picture.scanout_color,
             publication ? publication->picture : 0,publication ? publication->layout : 0,
             publication ? publication->continuity : 0,publication && publication->target ? publication->target->generation() : 0,
             scene_trace::ns(publication ? publication->fixed_sample_ns.value_or(-1) : -1),
             publication && publication->source_pixels_current});
    const bool physical_only=!publication || !publication->scene;
    if (!physical_only) {
        if (!output) output=std::make_unique<VisualSceneOutput>(g_device,LiveSubmissions::limit);
        fixed_scene_time=publication->fixed_sample_ns;
        g_scene_texture.content=publication->source_content;
        const bool present_source=publication->can_present_source();
        output->publish(std::move(publication->scene),publication->target);
        // Continuous output may borrow physical pixels only if the retained
        // recording matches the same requested visual sample.
        if (!present_source)
            g_scene_texture.source_recording=std::move(publication->source_recording);
        if ((!present_source && !g_scene_texture.source_recording) ||
            publication->target->color()!=source.color || publication->target->generation()!=source.generation) {
            g_scene_texture.source_recording.reset();
            source.owner.reset();
            g_scene_texture.group.reset();
            return;
        }
    } else {
        if (publication) {
            if (!publication->source_pixels_current || !publication->target || !source.owner ||
                publication->target->color()!=source.color ||
                publication->target->generation()!=source.generation)
                throw std::runtime_error("Native physical surface publication does not match the selected image");
        } else if (source.requires_visual_scene) {
            throw std::runtime_error("native world surface has no visual owner publication");
        }
        fixed_scene_time.reset();
        if (output) output->reset();
    }
    // Only the discrete/materialized path needs this binding. The previous
    // complete publication may have handed its compatible group to us.
    if (!g_scene_texture.group) {
        g_scene_texture.group.reset(make_blit_group(source.color));
        if (!g_scene_texture.group) throw std::runtime_error("cannot sample sealed native surface");
    }
    if (physical_only && source.owner && source.color && source.generation)
        hw::scene_close_visual_roster(g_picture.publication.time_ns);
}
} // namespace visual

void stage_visual_publication() {
    if (!prepared_source || !prepared_source->layout) return;
    auto &source=*prepared_source;
    source.visual=hw::take_visual_scene(source.picture.frame,std::exchange(source.layout,0),
                                       source.picture.publication.time_ns);
}

SourceProgress submit_until(std::chrono::steady_clock::time_point deadline,CaptureWork *capture=nullptr);

at1::window_ui::FittedViewport picture_viewport(const native_video::BlitParams &params,native_video::SceneExtent drawable) {
    return {static_cast<int>((drawable.width - params.target_width) / 2),
            static_cast<int>((drawable.height - params.target_height) / 2),
            static_cast<int>(params.target_width), static_cast<int>(params.target_height)};
}

bool window_fits_drawable(at1::ui_coordinates::DisplayMetrics display,native_video::SceneExtent drawable) {
    return at1::ui_coordinates::valid(display) &&
        display.drawable_width==int(drawable.width) && display.drawable_height==int(drawable.height);
}

WindowReceipts encode_picture(At1VkEncoder enc,At1VkTexture present_texture,const RetainedPicture &picture,
                              const native_video::BlitParams &params,At1VkDescriptorSet retained_group,
                              std::uint64_t &content_key,std::optional<std::array<unsigned,4>> black_bounds={},
                              const VisualSceneOutput::Slot *slot=nullptr) {
    wt::Scope s(wt::kRenderPass);
    const native_video::SceneExtent drawable{at1VkTextureGetWidth(present_texture),at1VkTextureGetHeight(present_texture)};
    const auto rect=picture_viewport(params,drawable);
    const auto window=plan_window_ui(picture.window,rect,drawable);
    const auto tag=(&picture==&g_picture) ? visual::blit_tag(slot,params,window,black_bounds) : 0;
    const bool preserved=tag && at1VkEncoderReusePresentation(enc,present_texture,tag);
    std::uint64_t previous_tag=preserved ? tag : 0;
    At1VkRenderPass rp=nullptr;
    std::optional<WindowRect> window_clip;
    if(!preserved) {
        auto color=AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        // A complete previous paint can also serve as a base for a changed
        // Screen rectangle. Both the unclipped image and the sampling chart
        // must match; source bounds alone say nothing about an acquired image.
        previous_tag=tag ? at1VkTextureSetPresentationContent(present_texture,tag) : 0;
        const auto previous=previous_tag;
        const native_video::PixelRect viewport{unsigned(rect.x),unsigned(rect.y),unsigned(rect.width),unsigned(rect.height)};
        native_video::RepaintRegion scene_damage;
        if (const auto box=visual::damage_since(tag,previous))
            scene_damage=native_video::project_affected_region(params,*box,viewport);
        const auto *old=scene_damage.bounded() ? visual::window_paint(previous) : nullptr;
        const auto damage=visual::changed_window_layers(previous,tag,rect,old ? old->identity.paint : 0,scene_damage);
        auto crop=black_bounds ? native_video::project_affected_region(params,native_video::PixelRect::from_array(*black_bounds),viewport) :
            native_video::RepaintRegion{};
        if (damage) {
            if (crop.bounded()) {
                const auto &[x,y,w,h]=crop.rect;
                const auto clip=intersect_window({int(x),int(y),int(w),int(h)},
                    {int(damage->x),int(damage->y),int(damage->width),int(damage->height)});
                crop=native_video::RepaintRegion::clipped({unsigned(clip.x),unsigned(clip.y),unsigned(clip.width),unsigned(clip.height)});
            } else crop=native_video::RepaintRegion::clipped(*damage);
        }
        const bool full_aperture=rect.width==int(drawable.width) && rect.height==int(drawable.height);
        const bool keep_bars=!damage && !crop.bounded() && !full_aperture && visual::retained_black_bars(tag,previous);
        color.view=present_texture;
        // The opaque full-screen triangle defines every color and alpha lane.
        const bool opaque_overwrite=damage ? crop.rect==*damage : !crop.bounded() && (full_aperture || keep_bars);
        color.loadOp=opaque_overwrite ? At1VkLoadOp_Undefined : At1VkLoadOp_Clear;
        color.storeOp=At1VkStoreOp_Store;
        color.clearValue={0.0,0.0,0.0,1.0};
        auto rd=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
        rd.colorAttachmentCount=1;rd.colorAttachments=&color;
        if (damage) {
            std::ranges::copy(damage->array(),rd.renderArea);
            window_clip=WindowRect{int(damage->x),int(damage->y),int(damage->width),int(damage->height)};
        } else if (keep_bars) {
            const visual::PaintRect aperture{unsigned(rect.x),unsigned(rect.y),unsigned(rect.width),unsigned(rect.height)};
            std::ranges::copy(aperture.array(),rd.renderArea);
        }
        rp=at1VkEncoderBeginRenderPass(enc,&rd);
        at1VkRenderPassSetViewport(rp, static_cast<float>(rect.x), static_cast<float>(rect.y),
                                        static_cast<float>(rect.width), static_cast<float>(rect.height), 0.0f, 1.0f);
        auto pipeline=g_blit;
        switch (params.pipeline()) {
        case native_video::BlitPipeline::native_size: pipeline=g_native_size_blit; break;
        case native_video::BlitPipeline::fractional_area: if (g_area_blit) pipeline=g_area_blit; break;
        case native_video::BlitPipeline::general: break;
        }
        at1VkRenderPassSetPipeline(rp,pipeline);
        at1VkRenderPassSetDescriptorSet(rp, 0, retained_group ? retained_group :
            g_scene_texture.group.get(), 0, nullptr);
        // Redraw pixels which became black as well as newly visible ones.
        if (!crop.bounded()) {
            at1VkRenderPassDraw(rp,3,1,0,0);
        } else if (crop.draws()) {
            at1VkRenderPassSetScissorRect(rp,crop.rect.x,crop.rect.y,crop.rect.width,crop.rect.height);
            at1VkRenderPassDraw(rp,3,1,0,0);
            at1VkRenderPassSetScissorRect(rp,0,0,drawable.width,drawable.height);
        }
    }
    if(!preserved)window.record(rp,rect,window_clip);
    const auto window_content=window.content;
    at1::VisualContent content;
    content.add(content_key);content.add(params.source_width);content.add(params.source_height);
    content.add(params.target_width);content.add(params.target_height);content.add(params.options);content.add(window_content);
    content.add(drawable.width);content.add(drawable.height);
    const bool overlay_drawn=g_overlay.on && g_overlay.group && drawable.width && drawable.height;
    content.add(overlay_drawn);
    if (overlay_drawn) {
        content.add(g_overlay.content_key);
        // the panel's own rectangle, cut to the window (a window made smaller than the panel shows its top left part)
        const std::uint32_t ox = std::min(g_overlay.x, drawable.width - 1), oy = std::min(g_overlay.y, drawable.height - 1);
        const std::uint32_t ow = std::min(g_overlay.width, drawable.width - ox), oh = std::min(g_overlay.height, drawable.height - oy);
        at1VkRenderPassSetScissorRect(rp, 0, 0, drawable.width, drawable.height); // independent of the HUD aperture
        at1VkRenderPassSetViewport(rp, static_cast<float>(ox), static_cast<float>(oy), static_cast<float>(ow), static_cast<float>(oh), 0.0f, 1.0f);
        at1VkRenderPassSetPipeline(rp, g_overlay.pipeline);
        at1VkRenderPassSetDescriptorSet(rp, 0, g_overlay.group, 0, nullptr);
        at1VkRenderPassDraw(rp, 3, 1, 0, 0);
    }
    if(rp)at1VkRenderPassEnd(rp);
    if(scene_trace::observing()) {
        std::uint64_t swapchain{};
        const auto image=at1VkTextureGetSurfaceImageIndex(present_texture,&swapchain);
        scene_trace::graphics(scene_trace::Stage::blit,
            {swapchain,image,tag,previous_tag,preserved,window_clip ? 1u : preserved ? 0u : 2u,window_content,overlay_drawn});
    }
    content_key=content_key && window_content && (!overlay_drawn || g_overlay.content_key) ? content.key() : 0;
    if (&picture==&g_picture && g_present_capture.armed())
        g_present_capture.encode(g_device,enc,present_texture,picture.capture_frame,params,g_video_limits.maxBufferSize);
    return window.receipts;
}

// Opt-in CPU wall-clock census for at most three adjacent native source markers.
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
    // The log format has eight historical slots. The two live kinds occupy
    // the first two; the remaining entries are zero.
    std::array<unsigned,8> records{}, transfers{}, exports{};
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

// The FIFO head owns these immutable upload rows and the native tape until
// its last operation. A visual turn between prefixes uses its own recording.
enum class SourceStage { unprepared, prepared, uploaded };
SourceStage source_stage=SourceStage::unprepared;
SourceProgress submit_until(PresentationClock::time_point deadline,CaptureWork *capture) {
    require_live_device();
    const bool bounded=deadline!=PresentationClock::time_point::max();
    const bool source_work=!g_commands.empty() || hw::scene_pending();
    if (!source_work && !capture) {
        submission_turns.cancel(SubmissionTurns::Work::source);
        stage_visual_publication();
        return SourceProgress::complete;
    }
    std::optional<draw_trace::Current> draw_scope;
    if (draw_trace::source_frame && !draw_trace::current) [[unlikely]]
        draw_scope.emplace(draw_trace::source_frame);
    const auto trace_frame = tail_trace::range().first || hitch_history::enabled() ? tail_trace::source_frame :
        LiveStep::threshold_ms() ? render_source_frame() : 0;
    const tail_trace::Scope source_submit("host-submit",trace_frame,g_commands.size());

    const bool card_work=hw::scene_pending();
    if(card_work && source_stage!=SourceStage::uploaded) {
        const tail_trace::Scope plan("source-plan",trace_frame,g_commands.size());
        const hitch_history::Scope cpu("source-plan","graphics",trace_frame,g_commands.size());
        if(source_stage==SourceStage::unprepared) {
            hw::scene_prepare(g_param_records);
            source_stage=SourceStage::prepared;
        }
        if(!hw::scene_plan_until(~0u,g_param_records,deadline))return SourceProgress::more;
    }
    bool device_work=capture || (card_work && hw::scene_needs_encoder());
    if (!device_work) {
        submission_turns.cancel(SubmissionTurns::Work::source);
    } else if (bounded) {
        if (!can_record(SubmissionTurns::Work::source)) {
            if (!hw::scene_has_logical_prefix())
                return post::try_idle() ? SourceProgress::waiting_gpu : SourceProgress::waiting_worker;
            // A retained World/Screen prefix mutates the owned composition,
            // not the Vulkan queue. Continue consuming the same ordered head
            // while prior work holds the recording credits.
            submission_turns.cancel(SubmissionTurns::Work::source);
            device_work=false;
        }
    } else {
        submission_turns.cancel(SubmissionTurns::Work::source);
        post::drain();
        g_live_submissions.admit(capture ? "capture-readback" : "resource",trace_frame);
    }
    if(source_work && source_stage!=SourceStage::uploaded) {
        const auto last=post::try_idle() ? g_live_submissions.last : post::g_state->previous_fence.load(std::memory_order_relaxed);
        hw::memlog_tick(g_device,last,render_source_frame());
        cache_flush_writes();
        g_layered_ink.flush();
        ensure_capacity();
        if(ps2::hitch::on()) {
            g_hitch_now.commands[kSceneDraw]+=g_commands.draws;
            g_hitch_now.commands[kNativeUi]+=g_commands.canvases;
            g_hitch_now.groups[kSceneDraw]+=g_commands.draw_groups;
            g_hitch_now.groups[kNativeUi]+=g_commands.canvas_groups;
            g_hitch_now.arena_bytes+=g_arena.size()*4;
        }
        upload_data();
        // Bank changes and clear-only source turns have no party parameters.
        // An empty upload would take the native upload lock without a copy.
        if(!g_param_records.empty())
            wt::write(g_device,g_params,0,g_param_records.data(),g_param_records.size()*kParamStride);
        source_stage=SourceStage::uploaded;
    }
    std::optional<EncodeFrontierTrace> frontier;
    const auto source = tail_trace::source_frame;
    if (EncodeFrontierTrace::admit(source)) frontier.emplace(source,g_serial);
    auto *const trace = frontier ? &*frontier : nullptr;
    At1VkEncoder enc{};
    if (device_work) {
        wt::Scope s(wt::kEncoder);
        enc = at1VkBeginEncoding(g_device);
        if (!enc) throw std::runtime_error("cannot begin source scene encoding");
        if (pass_timing_enabled())
            at1VkEncoderInsertDebugMarker(enc,view("at1-timing:source-scene"));
    }
    const auto tail_encode_from = tail_trace::includes(trace_frame) ? tail_trace::Clock::now() : tail_trace::Clock::time_point{};
    if (trace) { trace->async=true; trace->begin=EncodeFrontierTrace::Clock::now(); }
    const auto scene_begin=trace ? EncodeFrontierTrace::Clock::now() : EncodeFrontierTrace::Clock::time_point{};
    const bool finished=!card_work || hw::scene_encode(enc,~0u,{g_group,g_params,g_data,g_cache,g_param_records},deadline);
    if(finished) {
        g_dispatches[kSceneDraw]+=g_commands.draws;
        g_dispatches[kNativeUi]+=g_commands.canvases;
        if(trace) {
            trace->records[kSceneDraw]=g_commands.draws;
            trace->records[kNativeUi]=g_commands.canvases;
        }
    }
    if(trace) {trace->phases[EncodeFrontierTrace::scene].wall=EncodeFrontierTrace::Clock::now()-scene_begin;trace->phases[EncodeFrontierTrace::scene].calls=1;}
    const auto suffix_begin=trace ? EncodeFrontierTrace::Clock::now() : EncodeFrontierTrace::Clock::time_point{};
    if(finished && source_work)stage_visual_publication();
    if (trace)
        trace->phases[EncodeFrontierTrace::suffix].wall=EncodeFrontierTrace::Clock::now()-suffix_begin
;
    if (trace) trace->end=EncodeFrontierTrace::Clock::now();
    if (tail_encode_from != tail_trace::Clock::time_point{}) {
        const auto end=tail_trace::Clock::now();
        tail_trace::event("host-encode",trace_frame,g_commands.size(),card_work,tail_encode_from,end);
    }
    // Publishing owner channels and the ordered composition can be CPU-only.
    // QueueWriteBuffer stages immutable copies for the next real submission;
    // no empty command buffer, GPU credit or fence is needed for an EE tick.
    std::shared_ptr<CaptureReadback::Result> pixels;
    if(finished && capture && enc) {
        const auto &image=capture->image;
        try {
            pixels=g_capture_readback.encode(enc,image.color,image.width,image.height,
                image.scale,image.x_scale,render_source_frame(),capture->cached.first_tile);
        } catch(...) {
            if(enc)at1VkEncoderRelease(enc);
            throw;
        }
    }
    const bool gpu_work=pixels || (card_work && hw::scene_encoded_work());
    if (gpu_work) {
        ++g_submits;
        if(wt::g_on)++wt::g_submits;
        if(ps2::hitch::on())++g_hitch_now.submits;
        auto &j=post::slot();
        j.scene_prefix=card_work ? hw::take_scene_prefix_receipt() : nullptr;
        j.capture=pixels;
        j.enc=enc;
        j.trace_route=capture ? "capture" : "source-scene-post";
        j.trace_frame=trace_frame;
        j.trace_commands=finished ? g_commands.size() : 0;
        j.frontier_frame=trace ? trace->frame : 0;
        j.frontier_serial=trace ? trace->serial : 0;
    } else if (enc) at1VkEncoderRelease(enc);
    if(finished && source_work) {
        if(card_work)hw::scene_submitted();
        g_commands={};
        ++g_serial;
        g_param_records.clear();
        g_arena.clear();
        source_stage=SourceStage::unprepared;
    }
    if(gpu_work)post::go();
    // Publish the mapping only after its promise has a submission owner.
    if(pixels)capture->cached.rgb=std::move(pixels);
    // A logical-only prefix can finish while recording credits are occupied.
    // Keep the capture at the head until its pack has an encoder and receipt.
    if(capture && !capture->cached.rgb)return SourceProgress::more;
    return finished ? SourceProgress::complete : SourceProgress::more;
}

void submit() {
    submit_until(PresentationClock::time_point::max());
}

// Match native_mip_pick and its conditional second tap. A varying LOD can
// reach the authored ceiling. A fixed LOD reaches only its active taps.
std::uint32_t mip_top_of(const std::uint32_t *mip) {
    if (!mip[0]) return 0;
    const std::uint32_t mxl = std::min((mip[0] >> 1) & 7u, 6u), mmin = (mip[0] >> 5) & 7u;
    if (mxl == 0 || mmin < 2) return 0;
    if (mip[0] & 1u) {
        const auto k = static_cast<int>(((mip[0] >> 16) & 0xfffu) ^ 0x800u) - 0x800;
        if (k <= 0) return 0;
        const unsigned rounding = (mmin & 1u) ? 15u : 8u;
        return std::min((unsigned(k) + rounding) / 16u, mxl);
    }
    return mxl;
}

static std::uint32_t scissor_pair(std::uint64_t pair) {
    return static_cast<std::uint32_t>(pair)&0x07ff07ffu;
}

std::uint32_t make_setup(const MaterialState &st, std::uint64_t attr, std::uint32_t *w, const Context *material = nullptr) {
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
    using Raster = hw::SceneRasterState;
    w[Raster::draw_flags] = flags;
    w[1] = 0;
    w[Raster::target_width] = c.native_width;
    w[Raster::color_psm] = static_cast<std::uint32_t>(c.frame >> 24) & 0x3Fu;
    w[Raster::color_write_mask] = static_cast<std::uint32_t>(c.frame >> 32);
    w[5] = 0;
    w[Raster::depth_psm] = zpsm;
    w[Raster::test_blend_sample_modes] = (static_cast<std::uint32_t>(c.test >> 1) & 7u) | ((static_cast<std::uint32_t>(c.test >> 12) & 3u) << 4) |
           ((static_cast<std::uint32_t>(c.test >> 17) & 3u) << 8) | ((static_cast<std::uint32_t>(c.alpha) & 0xFFu) << 12) |
           ((static_cast<std::uint32_t>(c.tex0 >> 35) & 3u) << 20) | ((static_cast<std::uint32_t>(c.clamp) & 0xFu) << 24) |
           ((static_cast<std::uint32_t>(st.scanmsk) & 3u) << 28);
    w[Raster::alpha_reference_dither] = static_cast<std::uint32_t>(c.test >> 4) & 0xFFu;
    w[Raster::blend_fixed_alpha_dither] = static_cast<std::uint32_t>(c.alpha >> 32) & 0xFFu;
    // The native material keeps all sixteen signed DIMX cells with the
    // original AREF/FIX bytes. Each register nibble contributes three bits.
    if (st.dthe & 1u)
        for (unsigned cell=0;cell<16;++cell)
            w[Raster::alpha_reference_dither+cell/8] |= std::uint32_t((st.dimx>>(cell*4))&7u) << (8+(cell%8)*3);
    w[Raster::scissor_x] = scissor_pair(c.scissor);
    w[Raster::scissor_y] = scissor_pair(c.scissor>>32);
    w[12] = w[13] = 0;
    w[Raster::texture_psm] = static_cast<std::uint32_t>(c.tex0 >> 20) & 0x3Fu;
    w[Raster::texture_log2_extent] = std::min<std::uint32_t>(static_cast<std::uint32_t>(c.tex0 >> 26) & 0xFu, 10u) | (std::min<std::uint32_t>(static_cast<std::uint32_t>(c.tex0 >> 30) & 0xFu, 10u) << 8);
    w[Raster::palette_offset] = static_cast<std::uint32_t>(c.tex0 >> 51) & 0xFu;
    w[Raster::palette_flags] = static_cast<std::uint32_t>(c.tex0 >> 56) & 0x1Fu;
    w[Raster::wrap_x] = (static_cast<std::uint32_t>(c.clamp >> 4) & 0x3FFu) | ((static_cast<std::uint32_t>(c.clamp >> 14) & 0x3FFu) << 16);
    w[Raster::wrap_y] = (static_cast<std::uint32_t>(c.clamp >> 24) & 0x3FFu) | ((static_cast<std::uint32_t>(c.clamp >> 34) & 0x3FFu) << 16);
    w[Raster::texture_alpha] = (static_cast<std::uint32_t>(st.texa) & 0xFFu) | ((static_cast<std::uint32_t>(st.texa >> 32) & 0xFFu) << 8);
    w[Raster::fog_rgb] = static_cast<std::uint32_t>(st.fogcol) & 0xFFFFFFu;
    w[22] = 0;
    w[Raster::maximum_depth] = z_max(zpsm);
    w[Raster::texture_color_mask] = 0xFFFFFFFFu;
    return flags;
}

// Mipmap sampling policy; all level images have explicit immutable source owners.
std::uint32_t make_mip(const MaterialState &st, std::uint64_t attr, std::uint32_t *m, const Context *material = nullptr) {
    std::fill(m, m + kMipWords, 0u);
    if (!(attr & 0x10u)) return 0;
    const Context &c = material ? *material : st.ctx[(attr >> 9) & 1u];
    const std::uint32_t lcm = c.tex1 & 1u, mxl = std::min<std::uint32_t>(static_cast<std::uint32_t>(c.tex1 >> 2) & 7u, 6u), mmag = static_cast<std::uint32_t>(c.tex1 >> 5) & 1u;
    const std::uint32_t mmin = static_cast<std::uint32_t>(c.tex1 >> 6) & 7u, l = static_cast<std::uint32_t>(c.tex1 >> 19) & 3u, kraw = static_cast<std::uint32_t>(c.tex1 >> 32) & 0xFFFu;
    const bool min_linear = mmin == 1 || mmin >= 4, levels = mxl > 0 && mmin >= 2;
    if (mmag == (min_linear ? 1u : 0u) && !levels) return 0;
    m[0] = 0x80000000u | lcm | (mxl << 1) | (mmag << 4) | (mmin << 5) | (l << 8) | (kraw << 16);
    return mip_top_of(m);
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

static bool prepare_surface(const SurfaceTarget &target);
static void shutdown_native(bool process_exit) noexcept;
static bool select_surface_programs();
static At1VkPresentMode choose_surface_mode(std::span<const At1VkPresentMode>, int request, bool allow_auto);
static bool window_scene_extents_fit(std::uint32_t width, std::uint32_t height, int percent);

static bool surface_capabilities(At1VkDevice device, At1VkSurfaceCapabilities &caps) {
    const auto status = at1VkSurfaceGetCapabilities(g_surface, device, &caps);
    if (status == At1VkStatus_Success && caps.formatCount && caps.presentModeCount &&
        (caps.usages & At1VkTextureUsage_ColorAttachment)) return true;
    std::fprintf(stderr, "[gpu] surface incompatible: capabilities status=%d formats=%zu presentModes=%zu usages=%llu\n",
                 int(status), caps.formatCount, caps.presentModeCount, static_cast<unsigned long long>(caps.usages));
    return false;
}

// Startup either creates the complete native Vulkan device or releases all
// resources. Headless probes may explicitly request a CPU Vulkan adapter.
static bool open_vulkan(const SurfaceTarget *target = nullptr) {
    const bool software_probe = !target && std::getenv("AT1_TEST_SOFTWARE_ADAPTER") != nullptr;
    if (os::env("PS2_GPU_VULKAN_LOG")=="1") {
        at1VkSetLogCallback(+[](At1VkLogLevel level,At1VkStringView message,void *) {
            if (!message.data) return;
            const auto length=message.length==AT1_VK_STRLEN ? std::strlen(message.data) : message.length;
            std::fprintf(stderr,"[vulkan] level=%u %.*s\n",unsigned(level),
                int(std::min<std::size_t>(length,4096)),message.data);
        },nullptr);
        at1VkSetLogLevel(At1VkLogLevel_Warn);
    }
    g_instance = at1VkCreateInstance(nullptr);
    if (!g_instance) {
        std::fprintf(stderr, "[gpu] Vulkan instance creation failed\n");
        return false;
    }
    const auto give_up = [&] {
        if (g_device) at1VkDeviceRelease(g_device);
        if (g_surface) at1VkSurfaceRelease(g_surface);
        at1VkInstanceRelease(g_instance);
        g_device = nullptr;
        g_surface = nullptr;
        g_surface_target = {};
        g_instance = nullptr;
        return false;
    };
    if (target && !prepare_surface(*target)) return give_up();
    auto descriptor = AT1_VK_DEVICE_DESCRIPTOR_INIT;
    descriptor.surface = g_surface;
    descriptor.preference = software_probe ? At1VkDevicePreference_Software :
        std::getenv("PS2_GPU_LOW_POWER") ? At1VkDevicePreference_LowPower : At1VkDevicePreference_HighPerformance;
    descriptor.uncapturedErrorCallbackInfo.callback = on_error;
    descriptor.deviceLostCallbackInfo.callback = on_device_lost;
    g_device = at1VkCreateDevice(g_instance, &descriptor);
    if (!g_device) {
        std::fprintf(stderr, "[gpu] Vulkan device creation failed\n");
        return give_up();
    }
    auto info = AT1_VK_DEVICE_INFO_INIT;
    if (at1VkDeviceGetInfo(g_device, &info) != At1VkStatus_Success) return give_up();
    g_vendor_id = info.vendorID;
    g_discrete_adapter = info.deviceType == At1VkDeviceType_DiscreteGPU;
    const bool software = info.deviceType == At1VkDeviceType_CPU;
    if (software && !software_probe) {
        std::fprintf(stderr, "[gpu] Vulkan CPU device refused (%.*s): native graphics requires a hardware GPU\n",
                     int(info.device.length), info.device.data);
        return give_up();
    }
    std::fprintf(stderr, "[gpu] Vulkan: %.*s (%.*s)%s\n", int(info.device.length), info.device.data,
                 int(info.description.length), info.description.data, software ? " (software device)" : "");
    if (g_surface) {
        auto caps = AT1_VK_SURFACE_CAPABILITIES_INIT;
        const bool compatible = surface_capabilities(g_device, caps);
        at1VkSurfaceCapabilitiesFreeMembers(caps);
        if (!compatible) return give_up();
    }
    if (at1VkDeviceGetLimits(g_device, &g_video_limits) != At1VkStatus_Success) return give_up();
#ifdef _WIN32
    g_save_vulkan_pipeline_cache = target && vulkan_pipeline_cache::enable(g_device);
#endif
    return true;
}

bool init(Mode m, const SurfaceTarget *target) {
    authored_scene::wide_geometry_owner.store(false,std::memory_order_release);
    if (m == Mode::off) return false;
    reset_native_images();
    g_display_resources.reset();hw::scene_surface_bindings({});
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
        // Only the preload touches the cache until it is joined. Vulkan device
        // creation can run alongside these CPU-only, bounded file reads.
        if (target && !locale_root.empty()) {
            try { locale_ready = std::async(std::launch::async, [] { g_hd.prepare_localization(); }); }
            catch (const std::system_error &) { g_hd.prepare_localization(); }
        } else if (!locale_root.empty()) {
            g_hd.prepare_localization();
        }
    };
    const bool early_locale = target && target->width && target->height && !locale_root.empty();
    if (early_locale) configure_hd(at1::hd::Consumer::UserHdLoading::background);
    if (!open_vulkan(target)) {
        std::fprintf(stderr, "[video] native PC scene could not select a %s Vulkan 1.3+ adapter\n",
            target ? "surface-compatible hardware" : "headless");
        return false;
    }
    std::fprintf(stderr, "[gpu] graphics API: Vulkan\n");
    std::fprintf(stderr, "[gpu] shader route: build-validated SPIR-V -> native Vulkan\n");
    // Namespace-owned scenes predate the dynamically loaded Vulkan layers.
    // Retire their resources before those layers' process-exit destructors.
    static const bool shutdown_registered=[] {
        return std::atexit([] { shutdown_native(true); })==0;
    }();
    if (!shutdown_registered) throw std::runtime_error("Cannot register native GPU shutdown");
    if (target && (!target->width || !target->height)) {
        std::fprintf(stderr, "[video] windowed renderer requires a nonempty initial drawable\n");
        return false;
    }
    if (target && (target->width > g_video_limits.maxTextureDimension2D || target->height > g_video_limits.maxTextureDimension2D)) {
        std::fprintf(stderr, "[video] initial drawable %ux%u exceeds granted maxTextureDimension2D=%u; choose a smaller client size/desktop mode\n",
                     target->width, target->height, g_video_limits.maxTextureDimension2D);
        return false;
    }
    g_live_submissions.bind_queue();
    g_capture_readback.prepare(g_device,g_device_lost);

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
    g_cache=make_buffer(std::uint64_t(kCacheWords)*4,At1VkBufferUsage_Storage|At1VkBufferUsage_CopyDst);
    g_cache_copy.assign(kCacheWords,0);

    At1VkDescriptorSetLayoutEntry le[3]{AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT};
    constexpr unsigned binding[]{2,3,6};
    for(unsigned i=0;i<3;++i) {
        le[i].binding=binding[i];le[i].visibility=At1VkShaderStage_Compute;
        le[i].type=i ? At1VkDescriptor_StorageBuffer : At1VkDescriptor_DynamicUniformBuffer;
    }
    At1VkDescriptorSetLayoutDescriptor ld=AT1_VK_DESCRIPTOR_SET_LAYOUT_DESCRIPTOR_INIT;
    ld.entryCount=3;ld.entries=le;g_layout=at1VkDeviceCreateDescriptorSetLayout(g_device,&ld);

    // Explicit caption groups also work without an editable text table.
    // Compile the material lane when any such group can publish a canvas.
    battle::active = battle::requested(os::env("PS2_AT1_NATIVE_LABELS"),os::env("PS2_AT1_BATTLE_TEXT"),
        os::env("PS2_AT1_NATIVE_BATTLE_NAMES"),os::env("PS2_AT1_NATIVE_BATTLE_COMMANDS"),
        os::env("PS2_AT1_NATIVE_BATTLE_HEADINGS"),os::env("PS2_AT1_NATIVE_BATTLE_STATS"));
    ensure_capacity();

    if (window_scene) {
        hw::Context hc{g_device, g_layout, g_scale, post::drain, g_discrete_adapter};
        g_pc_scene = hw::scene_init(hc);
        if (!g_pc_scene) throw std::runtime_error("native PC scene initialization failed");
        hw::scene_visual_reset();
        const auto authored_ready=hw::authored_scene_init(g_device);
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
    at1::hud_source::enabled.store(true,std::memory_order_release);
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
    return bool(hw::scene_dialogue_end(ticket,g_param_records,edge==Edge::finish_empty_body));
}

namespace {
bool draw_hud_caption(const at1::native_ui::CanvasTarget &,const at1::native_ui::Canvas &,const char **);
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
    flush_all();submit();
    return at1::native_ui::make_ink_stream(canvas,resolve,words);
}
}
bool draw_native_ui(const at1::native_ui::CanvasTarget &target, const at1::native_ui::Canvas &canvas, const char **reason) {
    if (reason) *reason = nullptr;
    const auto refuse = [&](const char *why) { if (reason) *reason = why; return false; };
    // Validate before mutating the native submit arena.
    // Refusal changes no arena, batch, CLUT, target or presentation state.
    if (g_mode != Mode::primary) return refuse("non-primary-renderer");
    if (!g_device || !g_pc_scene) return refuse("native-ui-pipeline-unavailable");
    if (const char *why=target.refusal(canvas))return refuse(why);
    if(at1::hud_source::active)return draw_hud_caption(target,canvas,reason);
    if(!target.intersects(canvas))return true;
    std::vector<std::uint32_t> glyph_words;
    at1::native_ui::InkStream ink_stream;
    ResidentBuffer ink_atlas;
    bool direct_high=false;
    unsigned chrome_offset=0;
    if(canvas.ink) {
        if(!canvas.ink_opacity)return true;
    } else if(!canvas.ink_layers.empty()) {
        try {
            if(!at1::native_ui::make_ink_stream(canvas,ink_stream))return refuse("ink-stream-invalid");
            ink_atlas=g_layered_ink.resolve(ink_stream);
            if(!ink_atlas)return refuse("layered-ink-atlas-capacity");
        } catch(const std::bad_alloc &) {return refuse("native-ui-allocation");}
    } else if (canvas.glyph_mode) {
        if (!canvas.glyph_opacity || (canvas.glyphs.empty() && canvas.chrome.empty())) return true;
        try {
            if (!at1::native_ui::make_glyph_stream(canvas, glyph_words)) return refuse("glyph-stream-invalid");
            direct_high=at1::native_ui::direct_high_coverage(canvas);
            chrome_offset=at1::native_ui::append_chrome(canvas.chrome,canvas.height,glyph_words);
            if(chrome_offset)glyph_words[3]=128; // Fade the complete panel once after compositing.
        }
        catch (const std::bad_alloc &) { return refuse("native-ui-allocation"); }
    } else {
        // Source-over with zero alpha changes no lane, including CT32 alpha
        // and CT24's physical high byte. Admission already checked opacity.
        if (canvas.caption ? canvas.caption->max_alpha*(canvas.tint>>24)/128==0 :
            std::none_of(canvas.rgba.begin(), canvas.rgba.end(),
                        [](auto pixel) { return pixel >> 24; })) return true;
    }
    const auto x = canvas.x;
    const auto width = canvas.width;
    flush_all(); // retire preceding uploads/batch BEFORE our independent canvas
    if(canvas.ink) {
        try {if(!resident_ink_stream(canvas,glyph_words))return refuse("resident-ink-atlas-capacity");}
        catch(const std::bad_alloc &){return refuse("resident-ink-allocation");}
    }
    hw::scene_position(static_cast<std::uint32_t>(g_commands.size()));
    const auto scene = hw::scene_canvas(target,canvas,
        static_cast<std::uint32_t>(g_param_records.size()*kParamStride),ink_atlas.get());
    if (!scene.logical_w) return refuse("native-canvas-target-unavailable");

    const auto count=width*canvas.height;
    const auto &payload=ink_atlas ? ink_stream.words : canvas.ink || canvas.glyph_mode ? glyph_words : canvas.pixels();
    const auto pixels=arena_append(payload.data(),payload.size()*4);
    push_params({0, 0, std::uint32_t(x), std::uint32_t(canvas.y),
        width, canvas.height, pixels, target.left, target.right, target.top, target.bottom, target.preserve_alpha,
        canvas.raster_scale, canvas.ink ? 9u : !canvas.ink_layers.empty() ? 8u : direct_high ? 6u : at1::native_ui::high_glyphs(canvas) ? 4u : canvas.glyph_mode ? 2u : unsigned(canvas.tint!=at1::native_ui::neutral_tint), count, canvas.width, std::uint32_t(canvas.x),
        scene.logical_w, scene.logical_h, scene.x, scene.y, scene.width, scene.height, hw::scene_x_projection(scene.x_scale),
        0,scene.source_x,scene.source_y,std::uint32_t(scene.logical_w!=0),chrome_offset,canvas.glyph_opacity,
        scene.physical_w,scene.physical_h,canvas.tint});
    dispatch_linear(kNativeUi, count * g_scale * g_scale);
    return true;
}

namespace {
std::shared_ptr<const owned_image::Palette> native_palette_view(
    const std::shared_ptr<const owned_image::Image> &,const scene_source::PaletteSource &);

struct BattleNumberAtlas {
    std::shared_ptr<const owned_image::Image> image;
    std::shared_ptr<const owned_image::Palette> palette;
};

std::optional<BattleNumberAtlas> battle_number_atlas(const at1::hud_source::TextureSource &source) {
    const auto &key=source.palette.image;
    const auto image=g_native_images.find({source.image.object,source.image.part,source.image.bank});
    const auto clut=g_native_images.find({key.object,key.part,key.bank});
    if (!image || !clut || image->width!=256 || image->height!=128 ||
        (image->format!=PSMT8 && image->format!=PSMT8H) || clut->format!=PSMCT32) return {};
    const auto palette=native_palette_view(clut,source.palette);
    if (!palette) return {};
    return BattleNumberAtlas{image,palette};
}
}

bool draw_battle_numbers(const at1::native_ui::CanvasTarget &target, const at1::battle_numbers::Draw &draw, const char **reason) {
    if (reason) *reason=nullptr;
    const auto refuse=[&](const char *why){if(reason)*reason=why;return false;};
    if (!at1::battle_numbers::valid(draw)) return refuse("invalid-number-owner");
    if (draw.frame!=renderer::input_source_frame() || draw.epoch!=at1::hud_source::epoch.load(std::memory_order_acquire))
        return refuse("number-frame-or-epoch");
    if (at1::hud_source::active) return refuse("number-transfer-active");
    const auto atlas=battle_number_atlas(draw.texture);
    if (!atlas) return refuse("number-source-content");
    at1::native_ui::Canvas canvas;
    try {
        if (!compose_battle_numbers(draw,*atlas->image,*atlas->palette,canvas)) return refuse("number-canvas");
        canvas.visual_owner={at1::native_ui::VisualProducer::battle_numbers,draw.source_owner,draw.party_ordinal};
    } catch (const std::bad_alloc &) { return refuse("number-allocation"); }
    // Every fallible source check is complete. The ordinary native canvas
    // owner copies pixels to its submit arena before this call returns.
    const auto &ticket=draw.party;
    const at1::hud_source::PartyCanvas part{ticket,draw.party_ordinal,draw.row.kind==at1::battle_numbers::Kind::stats};
    const bool party=ticket.invocation && ticket.frame==draw.frame && ticket.epoch==draw.epoch;
    const at1::hud_source::PartyCanvasScope scoped_party(party?&part:nullptr);
    if (!draw_native_ui(target,canvas,reason)) return false;
    if (trace_number(draw.frame-1)) {
        const auto a=draw.row.current.number.text(),b=draw.row.maximum.number.text();
        std::fprintf(stderr,"[at1-battle-numbers] frame=%llu native=%.*s%c%.*s at=%d,%d glyphs=%u\n",
            static_cast<unsigned long long>(draw.frame-1),int(a.size()),a.data(),
            draw.row.kind==at1::battle_numbers::Kind::burst?'%':'/',int(b.size()),b.data(),
            canvas.x,canvas.y,draw.row.glyphs());
    }
    return true;
}

namespace {
struct SurfaceFragment {
    const char *entry;
    At1VkRenderPipeline SurfacePrograms::*slot;
    const char *vertex="vs";
    bool unorm_only{};
};
bool create_surface_programs(SurfaceShader &shader,At1VkShaderProgram program_id,At1VkDescriptorSetLayout bindings,
        SurfacePrograms &program,std::initializer_list<SurfaceFragment> fragments,bool blending) {
    if(!shader.module) {
        shader.module=at1VkLoadShaderProgram(g_device,program_id);
        if(!shader.module)return false;
    }
    if(!shader.layout) {
        auto descriptor=AT1_VK_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        descriptor.descriptorSetLayoutCount=1;descriptor.descriptorSetLayouts=&bindings;
        shader.layout=at1VkDeviceCreatePipelineLayout(g_device,&descriptor);
        if(!shader.layout)return false;
    }
    auto blend=AT1_VK_BLEND_STATE_INIT;
    blend.color.operation=blend.alpha.operation=At1VkBlendOperation_Add;
    blend.color.srcFactor=At1VkBlendFactor_SrcAlpha;blend.color.dstFactor=At1VkBlendFactor_OneMinusSrcAlpha;
    blend.alpha.srcFactor=At1VkBlendFactor_One;blend.alpha.dstFactor=At1VkBlendFactor_OneMinusSrcAlpha;
    auto color=AT1_VK_COLOR_TARGET_STATE_INIT;color.blend=blending ? &blend : nullptr;
    auto fragment=AT1_VK_FRAGMENT_STATE_INIT;
    fragment.module=shader.module;fragment.targetCount=1;fragment.targets=&color;
    auto descriptor=AT1_VK_RENDER_PIPELINE_DESCRIPTOR_INIT;
    descriptor.layout=shader.layout;descriptor.vertex.module=shader.module;
    descriptor.fragment=&fragment;
    color.format=program.format;
    bool ready=true;
    for(const auto &[entry,slot,vertex,unorm_only]:fragments) {
        if(unorm_only && program.format!=At1VkTextureFormat_BGRA8Unorm &&
           program.format!=At1VkTextureFormat_RGBA8Unorm)continue;
        descriptor.vertex.entryPoint=view(vertex);
        fragment.entryPoint=view(entry);
        program.*slot=at1VkDeviceCreateRenderPipeline(g_device,&descriptor);
        if(!(program.*slot)) {ready=false;break;}
    }
    return ready;
}

At1VkDescriptorSetLayout create_window_layout() {
    At1VkDescriptorSetLayoutEntry entries[3]={AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT};
    for(unsigned i=0;i<3;++i) {
        entries[i].binding=i;
        entries[i].visibility=i==2?At1VkShaderStage_Fragment:At1VkShaderStage_Vertex|At1VkShaderStage_Fragment;
        entries[i].type=i?At1VkDescriptor_StorageBuffer:At1VkDescriptor_UniformBuffer;
    }
    auto descriptor=AT1_VK_DESCRIPTOR_SET_LAYOUT_DESCRIPTOR_INIT;
    descriptor.entryCount=std::size(entries);descriptor.entries=entries;
    return at1VkDeviceCreateDescriptorSetLayout(g_device,&descriptor);
}
WindowPlan plan_window_ui(const WindowPicture &window,at1::window_ui::FittedViewport fitted,native_video::SceneExtent drawable) {
    WindowPlan plan;
    plan.drawable=drawable;
    at1::VisualContent content;
    bool known=true;
    plan.content=content.key();
    if((!window.visible_hud() && !window.layers[1]) ||
       !g_window_pipeline || !window_fits_drawable(window.display,drawable) ||
       !at1::window_ui::same_display(window.display,at1::window_ui::display()))return plan;
    const auto append=[&](const WindowLayer &layer,unsigned draws) {
        if (!draws || !layer.gpu || !layer.gpu->group) return false;
        const bool hud=layer.packet.layer==at1::window_ui::Layer::hud;
        const auto instances=hud ? at1::window_ui::hud_fitted_instances(window.display,fitted)
                                 : std::optional<std::uint32_t>{0};
        if(!instances)return false;
        plan.layers[plan.count]=&layer;
        plan.draws[plan.count++]={layer.content_revision,draws,*instances,hud};
        known=known && layer.content_revision;
        content.add(layer.content_revision);content.add(draws);content.add(hud);content.add(*instances);
        return true;
    };
    // A carried base contributes just its prefix and has no current UI ticket.
    if(const auto &base=window.encounter_base;base && !g_overlay.on)
        append(*base,base->packet.encounter_base_draws);
    for(unsigned i=0;i<window.layers.size();++i) {
        const auto &layer=window.layers[i];
        if(layer && append(*layer,unsigned(layer->packet.draws.size())))
            plan.receipts[i]={layer->packet.frame,layer->packet.space.display.revision,layer->packet.owner_epoch,layer->packet.layer};
    }
    plan.content=known ? content.key() : 0;
    return plan;
}

WindowLayerPaint WindowPlan::layer_paint(unsigned index,const WindowRect &fitted) const {
    const auto &draw=draws[index];
    const WindowRect full{0,0,int(drawable.width),int(drawable.height)};
    const auto clip=draw.hud ? fitted : full;
    const auto &layer=*layers[index];
    const auto &packet=layer.packet;
    const auto trim=(draw.first_instance>>at1::window_ui::draw_index_bits)&32767u;
    const bool letterbox=draw.first_instance&at1::window_ui::letterbox_bit;
    const float scale=letterbox ? float(full.height-trim)/full.height : 1.f;
    const float sx=float(full.width)/packet.space.width*scale, sy=float(full.height)/packet.space.height*scale;
    WindowLayerPaint result;
    result.quads.reserve(draw.draws);
    for (unsigned i=0;i<draw.draws;++i) {
        const auto &quad=packet.draws[i];
        const float anchor=1.f-.5f*float((quad.side>>28)&3u);
        const float dx=letterbox ? anchor*full.width*(1.f-scale) : float(trim/2)-anchor*trim;
        const float dy=letterbox ? float(trim/2) : 0.f;
        // Include a pixel on either edge for host/shader f32 raster rounding.
        // Clip before converting: off-window geometry is valid.
        const auto edge=[](float x,int limit) {return std::clamp(x,0.f,float(limit));};
        const int x=int(std::floor(edge(quad.left*sx+dx,full.width)))-1;
        const int y=int(std::floor(edge(quad.top*sy+dy,full.height)))-1;
        const int right=int(std::ceil(edge(quad.right*sx+dx,full.width)))+1;
        const int bottom=int(std::ceil(edge(quad.bottom*sy+dy,full.height)))+1;
        const auto bounds=intersect_window({x,y,right-x,bottom-y},clip);
        result.bounds=unite_window(result.bounds,bounds);
        result.quads.push_back({layer.quad_revisions[i],bounds});
    }
    return result;
}

void WindowPlan::record(At1VkRenderPass pass,WindowRect fitted,std::optional<WindowRect> clip) const {
    if (!count)return;
    at1VkRenderPassSetViewport(pass,0,0,float(drawable.width),float(drawable.height),0,1);
    at1VkRenderPassSetPipeline(pass,g_window_pipeline);
    std::optional<bool> previous_hud;
    At1VkDescriptorSet group{};
    for(unsigned i=0;i<count;++i) {
        const auto &draw=draws[i];
        if(previous_hud!=draw.hud) {
            auto area=draw.hud ? fitted : WindowRect{0,0,int(drawable.width),int(drawable.height)};
            if (clip) area=intersect_window(area,*clip);
            at1VkRenderPassSetScissorRect(pass,unsigned(area.x),unsigned(area.y),unsigned(area.width),unsigned(area.height));
            previous_hud=draw.hud;
        }
        const auto *payload=layers[i]->gpu.get();
        if(group!=payload->group)
            at1VkRenderPassSetDescriptorSet(pass,0,group=payload->group,0,nullptr);
        g_window_payload_pool.record(payload);
        at1VkRenderPassDraw(pass,6,draw.draws,0,draw.first_instance);
    }
}
}

bool draw_window_ui(const at1::window_ui::Canvas &canvas,const char **reason) {
    if(reason)*reason=nullptr;
    const auto refuse=[&](const char *why){if(reason)*reason=why;return false;};
    if(g_mode!=Mode::primary || !g_device || !has_surface() || g_device_lost.load(std::memory_order_acquire))return refuse("window-renderer-unavailable");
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
            layer->content_revision=shown->content_revision;
            layer->quad_revisions=shown->quad_revisions;
            return g_window_pictures.stage(std::move(layer)) || refuse("window-source-retired");
        }
        if(auto *pending=g_window_pictures.pending_hud(packet);
           pending && g_window_payload_pool.exclusive(pending->gpu) && draw_bytes<=pending->gpu->draw_capacity && atlas_bytes<=pending->gpu->atlas_capacity) {
            // The previous payload is a byte/field-identical prefix of this
            // same unpresented frame. Its unused suffix has no GPU readers.
            const auto draws=pending->packet.draws.size(),pixels=pending->packet.atlas.size();
            const auto draw_offset=draws*sizeof(at1::window_ui::Draw);
            const auto atlas_offset=pixels*sizeof(std::uint32_t);
            pending->update_quad_revisions(packet,shown.get(),++g_window_content_revision,draws);
            at1VkUploadBuffer(g_device,pending->gpu->draws,draw_offset,packet.draws.data()+draws,draw_bytes-draw_offset);
            if(atlas_bytes>atlas_offset)
                packet.atlas.visit(pixels,[&](std::size_t offset,std::span<const std::uint32_t> block){
                    at1VkUploadBuffer(g_device,pending->gpu->atlas,offset*sizeof(std::uint32_t),block.data(),block.size_bytes());
                });
            pending->packet=std::move(packet);
            return true;
        }
        auto layer=std::make_shared<WindowLayer>();layer->packet=std::move(packet);
        const bool pooled=canvas.layer==at1::window_ui::Layer::hud;
        // Read Vulkan's completed prefix directly. Staging may overlap a post
        // handoff and must not mutate the LiveSubmissions owner's counters.
        const auto completed=pooled ? at1VkDeviceGetCompletedSubmissionIndex(g_device) : 0;
        auto payload=pooled ? g_window_payload_pool.acquire(draw_bytes,atlas_bytes,completed) : nullptr;
        if (!payload) {
            payload=std::make_shared<WindowLayer::Payload>();
            auto &gpu=*payload;
            const auto capacity=[&](std::size_t bytes,std::size_t floor) {
                if(!pooled)return bytes;
                // Window UI validity bounds both requested sizes well below
                // size_t max. Round up for amortized growth, but never past Vulkan.
                return std::size_t(std::min<std::uint64_t>(std::bit_ceil(std::max(bytes,floor)),limit));
            };
            gpu.draw_capacity=capacity(draw_bytes,256);gpu.atlas_capacity=capacity(atlas_bytes,1024);
            const auto buffer=[&](std::size_t bytes,At1VkBufferUsage usage) {
                At1VkBufferDescriptor desc=AT1_VK_BUFFER_DESCRIPTOR_INIT;desc.size=bytes;desc.usage=usage|At1VkBufferUsage_CopyDst;
                return at1VkDeviceCreateBuffer(g_device,&desc);
            };
            gpu.surface=buffer(16,At1VkBufferUsage_Uniform);
            gpu.draws=buffer(gpu.draw_capacity,At1VkBufferUsage_Storage);
            gpu.atlas=buffer(gpu.atlas_capacity,At1VkBufferUsage_Storage);
            if(!gpu.surface || !gpu.draws || !gpu.atlas)return refuse("window-buffer-allocation");
            At1VkDescriptorSetEntry entries[3]={AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_ENTRY_INIT};
            const At1VkBuffer buffers[]{gpu.surface,gpu.draws,gpu.atlas};
            for(unsigned i=0;i<3;++i){entries[i].binding=i;entries[i].buffer=buffers[i];entries[i].size=AT1_VK_WHOLE_SIZE;}
            At1VkDescriptorSetDescriptor desc=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;desc.layout=g_window_layout;desc.entryCount=3;desc.entries=entries;
            gpu.group=at1VkDeviceCreateDescriptorSet(g_device,&desc);
            if(!gpu.group)return refuse("window-group-allocation");
            if(pooled)g_window_payload_pool.remember(payload,completed);
        }
        auto &gpu=*payload;
        const float surface[]{float(current.drawable_width),float(current.drawable_height),float(canvas.space.width),float(canvas.space.height)};
        at1VkUploadBuffer(g_device,gpu.surface,0,surface,sizeof surface);
        at1VkUploadBuffer(g_device,gpu.draws,0,layer->packet.draws.data(),draw_bytes);
        layer->packet.atlas.visit(0,[&](std::size_t offset,std::span<const std::uint32_t> block){
            at1VkUploadBuffer(g_device,gpu.atlas,offset*sizeof(std::uint32_t),block.data(),block.size_bytes());
        });
        // A late/dropped source cannot overwrite a retained page. Once sealed
        // a layer is immutable; an encoded async job owns its references.
        layer->gpu=std::move(payload);
        layer->update_quad_revisions(layer->packet,shown.get(),++g_window_content_revision);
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

static void append_scene_material(Batch &batch, const std::uint32_t *raster,
                                                const std::uint32_t *mipmaps,
                                                const SpriteImageMaterial &source) {
    auto &material = batch.materials.emplace_back();
    std::copy_n(raster, kSetupWords, material.raster.data());
    material.mip_policy = mipmaps[0];
    material.image = source.texture;
    material.surface = source.surface;
    material.sample_u = source.sample_u;
    material.raster_band = source.raster_band;
    batch.last_source = source;
    batch.any_mip |= material.mip_policy != 0;
}

static void record_pointer_sprite(Batch &batch,const Vertex *vertices) {
    const auto *proof=at1::hud_source::active_pointer;
    if(!proof || !at1::hud_source::current(*proof))return;
    const auto xyz=[](const Vertex &v) {return std::uint64_t(v.x)|(std::uint64_t(v.y)<<16)|(std::uint64_t(v.z)<<32);};
    if(xyz(vertices[0])!=proof->first.actual || xyz(vertices[1])!=proof->second.actual)return;
    if(batch.pointer_count==batch.pointer_parts.size())batch.pointer_overflow=true;
    else batch.pointer_parts[batch.pointer_count++]={std::uint32_t(batch.prims.size()/kPrimWords),proof->first};
}

// Preserve real source geometry before the fixed GS scissor discards it.
// It shares the material resolver and immutable command ordering, retaining
// source-owned images and explicit surface identities throughout the draw.
static bool draw_native_unclipped(const State &st, std::uint64_t attr, const SetupCache &cache,
                           std::uint32_t (&record)[kPrimWords],
                           const std::uint32_t *s,const Vertex *vertices,int vertex_count,
                           const SpriteImageMaterial &source_image) {
    if (!g_pc_scene) return false;
    const char *refusal = nullptr;
    if (!hw::scene_unclipped_visible(s,record,0,&refusal)) {
        const auto frame = render_source_frame();
        if (scene_audit_includes(frame))
            hw::scene_audit_wide_refusal(hw::WideRefusal::visibility,refusal,frame,
                static_cast<std::uint32_t>(g_commands.size()),
                {st.ctx[(attr>>9)&1u].native_color,st.ctx[(attr>>9)&1u].native_depth,
                 s[3],s[6],st.ctx[(attr>>9)&1u].native_width,st.ctx[(attr>>9)&1u].native_height});
        return false;
    }
    auto &b=g_batch;
    emit_all();

    const auto &target=st.ctx[(attr>>9)&1u];
    b.width=target.native_width;b.height=target.native_height;
    b.color_format=s[3];b.depth_format=s[6];
    b.color_resource=target.native_color;b.depth_resource=target.native_depth;
    b.zte=(s[0]&512u)!=0; b.zwrite=b.zte && !(s[0]&32u);
    // Material hazards conservatively cover the source target. These bounds
    // are planner metadata only; native vertex/scissor selection uses raw XY.
    b.minx=b.miny=0; b.maxx=int(b.width)-1; b.maxy=int(b.height)-1;
    append_scene_material(b,s,cache.mip,source_image);
    if (hd_material_tracking()) {
        const auto request=hd_request(st,attr);
        const auto caption=battle::active
            ? scene_battle_caption(request,s,vertices,vertex_count,unsigned(st.prim&7u))
            : battle::no_caption;
        b.material_evidence.push_back({request,caption});
    }
    mark_scene_static_material(s,record,vertex_count,bool(source_image.texture));
    record[0]=0; record[2]=0; record[3]=std::uint32_t(b.maxx)|(std::uint32_t(b.maxy)<<16);
    if((attr&7u)==6 && vertex_count==2)record_pointer_sprite(b,vertices);
    b.prims.append(record,kPrimWords);

    plan_hd(1);
    auto batch=scene_input(b,b.prims.data(),1);
    batch.wide_only=true;
    record_scene_input(b,batch);
    reset_batch(); // discard the temporary shape; canonical queue is unchanged
    return true;
}

static std::optional<hw::ScenePartySprite> scene_party_sprite(const Vertex *v,unsigned primitive) {
    namespace packets = at1::hud_source;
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

static bool draw_impl(const State &st, const Vertex *v, int count, const at1::hud_source::TextureSource &image,
                      std::uint32_t sample_u,
                      const ::at1::display_resources::RasterBand &band={}) {
    if (draw_original_hud(st,v,count,image))return true;
    std::uint64_t attr = st.prim;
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
        cache.key = std::uint64_t(c.native_width) | (std::uint64_t(c.native_height) << 16) |
            (std::uint64_t(w[3]) << 32) | (std::uint64_t(w[6]) << 40);
        cache.mip_top = make_mip(st, attr, cache.mip);
    }
    const std::uint32_t *setup = cache.setup;
    const std::uint32_t flags = cache.flags;
    auto sampled=band;
    // The guest chart produces ordinary level-zero PSMCT24 texels. Other
    // image interpretations and replacement lookups need the exact bytes.
    if(!sampled && g_band_image.band && is_band_image(image.image) && !image.surface && !image.palette &&
       prim==6 && count==2 && !sample_u && !cache.mip_top && setup[14]==PSMCT24 &&
       (flags&(2u|16u))==(2u|16u) && !hd_material_tracking()) {
        const auto [width,height]=owned_image::source_texture_extent(setup);
        if(width>=::at1::backdrop::width+2*g_band_image.band.padding && width<=g_band_image.width &&
           height==::at1::backdrop::band_height)
            sampled=g_band_image.band;
    }
    sampled.tiles.reset();
    auto source_image=sampled ? SpriteImageMaterial{} : scene_sprite_image(image,setup,cache.mip);
    source_image.sample_u=sample_u;source_image.raster_band=std::move(sampled);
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
        const bool admitted=draw_native_unclipped(st,attr,cache,rec,setup,v,count,source_image);
        return admitted;
    }

    if (g_batch_log_frame > 1 && render_source_frame() == g_batch_log_frame) {  // PS2_BATCH_LOG=<frame>: every shape of that frame, for working out how the batches could be cut differently offline
        int r[4] = {0, 0, 0, 0};
        const bool ok = (flags & 2u) && texel_rect(setup, v, count, prim, fst, r);
        std::fprintf(stderr, "[shape] box %d %d %d %d tex %d ok %d rect %d %d %d %d image_format %u color %llu depth %llu size %ux%u color_format %u zte %d zmsk %d key %llu\n", minx, miny, maxx, maxy, (flags & 2u) ? 1 : 0, ok, r[0], r[1], r[2], r[3], setup[14],static_cast<unsigned long long>(c.native_color),static_cast<unsigned long long>(c.native_depth),
                     c.native_width,c.native_height,setup[3], (flags & 512u) ? 1 : 0, (flags & 32u) ? 1 : 0, static_cast<unsigned long long>(cache.key));
    }

    Batch &b = g_batch;
    const bool zte = flags & 512u;
    const std::uint64_t key = cache.key;
    if (b.key != ~0ull && (b.key != key || b.color_resource!=c.native_color || b.depth_resource!=c.native_depth)) {
        g_why = kWhyKey;
        emit_all();
    }

    if (b.prims.empty()) {
        b.color_resource=c.native_color;b.depth_resource=c.native_depth;

        b.key = key;
        b.width=c.native_width;b.height=c.native_height;
        b.color_format=setup[3];b.depth_format=setup[6];
        b.zte = false;
        b.zwrite = false;

    }
    b.zte = b.zte || zte;
    b.zwrite = b.zwrite || (zte && !(flags & 32u));
    const auto materials = b.materials.size();
    const bool track_texture = hd_material_tracking();
    if (track_texture && b.material_evidence.empty()) b.material_evidence.resize(materials);
    const auto request = track_texture ? hd_request(st, attr) : at1::hd::Request{};
    const auto caption = track_texture && battle::active
        ? scene_battle_caption(request,setup,v,count,prim) : battle::no_caption;
    const bool same_caption = !track_texture || (!b.material_evidence.empty() &&
        b.material_evidence.back().caption == caption);
    const bool same_source = materials && b.last_source == source_image;
    const bool same_material = same_source && same_caption &&
        (b.setup_serial == cache.serial ||
         (std::equal(b.materials.back().raster.words.begin(),b.materials.back().raster.words.end(),setup) &&
          b.materials.back().mip_policy == cache.mip[0] &&
          (!track_texture || hd_same(b.material_evidence.back().request,request))));
    const auto material_index = static_cast<std::uint32_t>(same_material ? materials - 1 : materials);
    if (!same_material) {
        append_scene_material(b,setup,cache.mip,source_image);
        if (track_texture || !b.material_evidence.empty()) b.material_evidence.push_back({request,caption});
        if (cache.mip[0]) ++(cache.mip_top ? g_mip_setups : g_filter_setups);
    }
    b.setup_serial = cache.serial;
    if (cache.mip[0]) ++(cache.mip_top ? g_mip_shapes : g_filter_shapes);
    mark_scene_static_material(setup,rec,count,bool(source_image.texture) ||
        (band && band.grid==::at1::display_resources::RasterGrid::guest));
    rec[0] = material_index;
    rec[2] = static_cast<std::uint32_t>(minx) | (static_cast<std::uint32_t>(miny) << 16);
    rec[3] = static_cast<std::uint32_t>(maxx) | (static_cast<std::uint32_t>(maxy) << 16);
    if (g_pc_scene && prim==6 && count==2) {
        record_pointer_sprite(b,v);
        if (const auto *p=at1::hud_source::active_portrait; p && p->first.portrait.invocation &&
            at1::hud_source::current(*p)) {
            const auto xyz=[](const Vertex &a) {return std::uint64_t(a.x)|(std::uint64_t(a.y)<<16)|(std::uint64_t(a.z)<<32);};
            if (xyz(v[0])==p->first.actual && xyz(v[1])==p->second.actual) {
                if (b.portrait_count==b.portraits.size()) b.portrait_overflow = true;
                else b.portraits[b.portrait_count++] = {std::uint32_t(b.prims.size()/kPrimWords),p->first};
            }
        }
    }
    if (at1::hud_source::active_scene_party && g_pc_scene && prim==6 && count==2) {
        if (const auto part=scene_party_sprite(v,unsigned(b.prims.size()/kPrimWords))) {
            // One stock member, not a complete-party finish. Draw unchanged.
            if (b.party_count==b.party.size()) b.party_overflow=true;
            else b.party[b.party_count++]=*part;
        }
    }
    b.prims.append(rec,kPrimWords);
    if (const auto *tip=at1::hud_source::active_dialogue_tip; tip && g_pc_scene && prim==6 && count==2 &&
        at1::hud_source::current(*tip)) [[unlikely]] {
        const auto xyz=[](const Vertex &a) {return std::uint64_t(a.x)|(std::uint64_t(a.y)<<16)|(std::uint64_t(a.z)<<32);};
        if (xyz(v[0])==tip->first.actual && xyz(v[1])==tip->second.actual)
            b.actor_tip={tip->first.frame,tip->first.scene_invocation,tip->first.owner,
                         std::uint32_t(b.prims.size()/kPrimWords-1)};
    }
    static_assert(kPrimWords==28&&kSetupWords==40);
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

void draw(const State &st, const Vertex *v, int count, const at1::hud_source::TextureSource &image, std::uint32_t sample_u) {
    draw_impl(st,v,count,image,sample_u);
}
void publish_band_image(const ::at1::display_resources::BandImage &image) {
    if(!image.valid())throw std::logic_error("Invalid captured backdrop IMAGE");
    g_band_image=image;
}
void draw_raster_band(const State &state,const Vertex *vertices,
                      const ::at1::display_resources::RasterBand &band) {
    if(band.tiles) {
        auto logical=band;
        logical.grid=::at1::display_resources::RasterGrid::guest;
        const auto tex0=state.ctx[(state.prim>>9)&1u].tex0;
        publish_band_image({std::move(logical),::at1::backdrop::texture_width(tex0)});
    }
    draw_impl(state,vertices,2,{},0,band);
}

std::optional<scene_source::RoomViewport> room_viewport(const Context &context) {
    // Pending raster batches can change the active target; certify after emission.
    emit_all();
    return hw::scene_room_viewport(context.native_color,context.native_depth,context.native_width,context.native_height);
}

void draw_world_geometry(const MaterialState &state,scene_source::WorldDraw object,const scene_source::Camera *camera,
                         std::optional<std::uint64_t> frame,const scene_source::WorldActorPose *actor,
                         const scene_source::WorldRoomView *room,std::uint64_t texture_surface) {
    hw::SceneWorldDraw draw{std::move(object)};
    const auto &source=draw.object;
    if (!g_pc_scene || !scene_source::valid(source,camera))
        throw std::logic_error("invalid persistent scene submission");
    // Bind the current native target and immutable source material before drawing.
    emit_all();
    const auto original_tint=source.tint;
    if (camera) {
        draw.object.frame=frame.value_or(camera->sample);
        draw.object.source.camera=*camera;
    }
    if (actor) scene_source::apply_actor_pose(draw.object,*actor);
    if (room) {
        draw.object.source.billboard=room->billboard;
        draw.object.tint=room->authored_alpha
            ? (room->rgba&0xffffffu)|(original_tint&0xff000000u) : room->rgba;
        draw.object.fog=room->fog;
        draw.room_visibility=room->visibility;
        draw.room_member=room->member;
    }
    const std::uint64_t attr=source.prim;
    const auto &material=state.ctx[(attr>>9)&1u];
    make_setup(state,attr,draw.setup.data(),&material);
    make_mip(state,attr,draw.mipmaps.data(),&material);
    draw.color_resource=material.native_color;draw.depth_resource=material.native_depth;
    draw.width=material.native_width;draw.height=material.native_height;
    if (texture_surface && (attr&16u)) {
        draw.texture_surface=texture_surface;
    } else {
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
    if (draw.native_image && g_hd.may_replace(material.tex0)) try {
        if (g_hd.source_keys()) g_hd.bind_sources(at1::resources::source_catalog.lease());
        const at1::hd::Request request{material.tex0,state.texa,material.clamp,
            ((material.tex1>>2)&7u)!=0 && ((material.tex1>>6)&7u)>=2};
        if (auto image=g_hd.lookup_native(request,draw.native_image)) {
            const auto region=replacement::source_region(request.tex0,request.clamp);
            const auto width=region.width?region.width:1u<<((request.tex0>>26)&15u);
            const auto height=region.height?region.height:1u<<((request.tex0>>30)&15u);
            if (image->width<width || image->height<height || image->width%width || image->height%height)
                g_hd.refuse();
            else {
                draw.replacement=hd_replacement(image,region.x,region.y,width,height);
                if(draw.replacement)g_hd.count_draw(1);
                else g_hd.refuse();
            }
        }
    } catch (const std::bad_alloc &) {
        g_hd.refuse();
    }
    hw::scene_position(static_cast<std::uint32_t>(g_commands.size()));
    hw::scene_world_draw(std::move(draw));

}

void retire_world_geometry(std::uint32_t begin,std::uint32_t bytes,scene_source::VisualTime retired) {
    // Finish prior ordered source-value preparation before removing its live
    // resource key. Retained frame leases continue to own the encoded buffers.
    flush_all();
    hw::scene_world_retire_range(begin,bytes,retired);
}

void prepare_world_uv(const std::shared_ptr<scene_source::WorldUvValue> &value) {
    emit_all();
    hw::scene_position(static_cast<std::uint32_t>(g_commands.size()));
    hw::scene_world_uv_prepare(value);
}

namespace {
#include "native_image_ingress.inc"
}

void upload_surface_rgb24(std::uint64_t resource,unsigned width,unsigned height,
                          std::span<const std::uint8_t> rgb,bool surround,
                          ::at1::display_resources::RasterLease raster) {
    if (!resource || !width || !height || width>2048 || height>2048 ||
        (raster ? !rgb.empty() : rgb.size()!=std::size_t(width)*height*3))
        throw std::invalid_argument("invalid native surface RGB image");
    if(raster) {
        upload_surface_pixels(resource,width,height,{},surround,std::move(raster));
        return;
    }
    auto pixels=std::make_shared<std::vector<std::uint32_t>>(std::size_t(width)*height);
    for(std::size_t i=0;i<pixels->size();++i)
        (*pixels)[i]=std::uint32_t(rgb[3*i])|(std::uint32_t(rgb[3*i+1])<<8)|(std::uint32_t(rgb[3*i+2])<<16);
    upload_surface_pixels(resource,width,height,std::move(pixels),surround,{});
}

void upload_surface_pixels(std::uint64_t resource,unsigned width,unsigned height,
                           std::shared_ptr<const std::vector<std::uint32_t>> pixels,bool surround,
                           ::at1::display_resources::RasterLease raster,::at1::display_resources::RasterGrid grid) {
    flush_all();
    hw::scene_position(static_cast<std::uint32_t>(g_commands.size()));
    hw::scene_surface_rgb24(resource,width,height,std::move(pixels),surround,std::move(raster),grid);
}

void publish_image(const at1_tim2_transfer::Upload &source) {publish_image(source,nullptr);}

void publish_image(const at1_tim2_transfer::Upload &source,std::vector<std::uint32_t> *owned_words) {
    owned_image::Publication cursor;
    while(!publish_image_step(source,owned_words,cursor)) {}
}

bool publish_image_step(const at1_tim2_transfer::Upload &source,std::vector<std::uint32_t> *owned_words,
                        owned_image::Publication &cursor,std::vector<std::uint8_t> *owned_bytes) {
    if(!cursor) {
        if(!source.valid() || !g_pc_scene || source.width>2048 || source.height>2048)
            throw std::runtime_error("Invalid native image publication");
        cursor=g_native_images.begin_upload({source.source.object,source.source.part,source.source.bank},
            {source.width,source.height,source.format},source.pixels,[] {},owned_words,owned_bytes);
    }
    if(!cursor.advance())return false;
    if(!cursor.result())throw std::runtime_error("Cannot publish native image resource");
    if(source.source==at1_tim2_transfer::SourceIdentity{::at1::backdrop::descriptor,0,0})g_band_image={};
    if(++g_image_publications==64) {
        std::erase_if(g_image_bindings,[](const auto &entry){return entry.second.expired();});
        std::erase_if(g_palette_views,[](const auto &entry){return entry.second.source.expired();});
        g_image_publications=0;
    }
    return true;
}

void retire_images(std::span<const std::uint64_t> objects) {
    // Open batches and retained frames keep their leases after retirement
    // removes the revision from future lookups.
    bool changed=false;
    for (auto object:objects) {
        if(!object || object==::at1::backdrop::descriptor)g_band_image={};
        if (object) changed|=g_native_images.release_object_ordered(object,[] {});
        else changed|=g_native_images.release_if_ordered([](const auto &key) {
            return !(key.object&at1_tim2_transfer::kNativeSourceBit);
        },[] {});
    }
    if (!changed) return;
    std::erase_if(g_image_bindings,[](const auto &entry){return entry.second.expired();});
    std::erase_if(g_palette_views,[](const auto &entry){return entry.second.source.expired();});
}

bool select_palette(const scene_source::PaletteSource &source) {
    if(!source)return false;
    const auto &key=source.image;
    if(g_band_image.band.tiles && is_band_image(key))materialize_band_image();
    const auto image=g_native_images.find({key.object,key.part,key.bank});
    if(!image)return false;
    return bool(native_palette_view(image,source));
}

void image_state(ps2::state::Stream &state,at1_tim2_transfer::Publications *receipts,
                 bool (*legacy)(const at1_tim2_transfer::Upload &)) {
    if(state.saving() && g_band_image.band.tiles)materialize_band_image();
    auto images=state.saving() ? g_native_images.snapshot() : std::vector<owned_image::SavedImage>{};
    // renderer::state transfers checkpoint ownership while the EE is stopped.
    // A resident image may already have been invalidated for later guest draws.
    at1_tim2_transfer::Publications restored;
    state.tag("images");
    state.vec(images,[&](auto &image) {
        state.pod(image.source);state.pod(image.layout);state.vec(image.pixels);
        const at1_tim2_transfer::SourceIdentity key{image.source.object,image.source.part,image.source.bank};
        const auto bits=owned_image::bits_per_sample(image.layout.format);
        if(!key || !key.valid() || !bits || !image.layout.width || !image.layout.height ||
           image.layout.width>2048 || image.layout.height>2048 ||
           (std::uint64_t(image.layout.width)*image.layout.height*bits+7)/8!=image.pixels.size())
            throw std::runtime_error("invalid native image snapshot");
        const at1_tim2_transfer::Upload value{key,image.layout.width,image.layout.height,image.layout.format,image.pixels};
        std::uint8_t ready{};
        if(state.format_version>=ps2::state::image_receipt_version) {
            if(state.saving() && receipts)ready=receipts->contains(key);
            state.pod(ready);
            if(ready>1)throw std::runtime_error("invalid native image receipt");
        } else if(state.loading() && legacy)ready=legacy(value);
        if(state.loading() && receipts && ready)restored.remember(value);
    });
    if(state.loading()) {
        g_band_image={};g_native_images.restore(images);g_image_bindings.clear();g_palette_views.clear();
        if(receipts)*receipts=std::move(restored);
    }
}

void restore_display(const ::at1::display_resources::Turn *turn) {
    g_display_resources=turn ? turn->resources : nullptr;
    std::array<hw::SceneSurfaceBinding,2> bindings{};
    if(turn)for(unsigned bank=0;bank<2;++bank)
        bindings[bank]={turn->resources->colors[bank].value,turn->resources->depth.value,
            PSMCT24,PSMZ16S,
            turn->resources->spec.width,turn->resources->spec.height};
    hw::scene_surface_bindings(bindings);
}

static void publish_target(const hw::SceneSurfaceBinding &target,
                           const ::at1::display_resources::Viewport &viewport,
                           const ::at1::display_resources::Clear &value,bool initializing,bool depth_write) {
    const bool trace_bank=target.display_chart && hitch_history::enabled();
    const auto source=ps2::renderer::input_source_frame();
    {
        const hitch_history::Scope flush(trace_bank ? "display-bank-flush-batch" : nullptr,"graphics",source,
                                        target.color,g_batch.prims.size()/kPrimWords,std::chrono::microseconds(250));
        flush_all();
    }
    hw::SceneBatch clear{};
    hw::SceneMaterial material{};
    using Raster = hw::SceneRasterState;
    auto &setup=material.raster;
    std::array<std::uint32_t,kPrimWords> rectangle{};
    const auto left=unsigned(viewport.left),top=unsigned(viewport.top);
    const auto right=left+viewport.width-1,bottom=top+viewport.height-1;
    setup[Raster::draw_flags]=2048u|(depth_write ? 512u : 0u);
    setup[Raster::target_width]=target.width;setup[Raster::color_psm]=target.color_format;
    setup[Raster::depth_psm]=target.depth_format;setup[Raster::test_blend_sample_modes]=1u<<8;
    setup[Raster::scissor_x]=left|(right<<16);setup[Raster::scissor_y]=top|(bottom<<16);setup[Raster::maximum_depth]=65535u;setup[Raster::texture_color_mask]=~0u;
    rectangle[1]=1;rectangle[2]=left|(top<<16);rectangle[3]=right|(bottom<<16);
    rectangle[4]=f2u(float(left));rectangle[5]=f2u(float(top));
    rectangle[6]=f2u(float(viewport.width));rectangle[7]=f2u(float(viewport.height));
    rectangle[11]=255u<<8;rectangle[13]=value.rgba;
    rectangle[20]=f2u(1.0f);rectangle[24]=value.depth;
    clear.prims=rectangle.data();clear.prim_count=value.enabled ? 1 : 0;
    clear.materials={&material,1};
    clear.width=target.width;clear.height=target.height;
    clear.color_format=target.color_format;clear.depth_format=target.depth_format;
    clear.zte=clear.zwrite=depth_write;
    clear.minx=int(left);clear.miny=int(top);clear.maxx=int(right);clear.maxy=int(bottom);
    clear.frame=render_source_frame();clear.input_source=source;
    clear.color_resource=target.color;clear.depth_resource=target.depth;
    clear.initialize_surfaces=initializing;
    clear.trace_display_bank=trace_bank;
    hw::scene_position(static_cast<std::uint32_t>(g_commands.size()));
    if(value.enabled && !target.display_chart && !depth_write && target.color_format==PSMCT16 &&
       viewport==::at1::display_resources::Viewport{0,0,target.width,target.height}) {
        hw::scene_clear_offscreen_rgba5551(clear,value.rgba);
        return;
    }
    {
        const hitch_history::Scope bind(trace_bank ? "display-bank-bind-target" : nullptr,"graphics",source,
                                       target.color,target.depth,std::chrono::microseconds(250));
        hw::scene_display_target(clear);
    }
    if(value.enabled) {
        const hitch_history::Scope record(trace_bank ? "display-bank-record-clear" : nullptr,"graphics",source,
                                         target.color,target.depth,std::chrono::microseconds(250));
        hw::scene_batch(clear,false);
    }
}

void publish_display(const ::at1::display_resources::Turn &turn) {
    namespace source=::at1::display_resources;
    if(!turn.resources || turn.draw_bank>1 || turn.present_bank!=(turn.draw_bank^1u) ||
       turn.resources->spec!=source::SurfaceSpec{640,448,source::ColorFormat::rgb8,source::DepthFormat::unsigned16} ||
       turn.viewport!=source::Viewport{0,0,640,448})
        throw std::logic_error("invalid authored display resource");
    g_display_resources=turn.resources;
    std::array<hw::SceneSurfaceBinding,2> bindings{};
    const auto source_frame=ps2::renderer::input_source_frame();
    const auto flags=turn.draw_bank | (unsigned(turn.initializing)<<1) | (unsigned(turn.clear.enabled)<<2);
    hitch_history::mark("display-bank-selection","graphics",source_frame,turn.resources->colors[turn.draw_bank].value,flags);
    {
        const hitch_history::Scope bind("display-bank-bind-resources","graphics",source_frame,
                                       turn.source_counter,turn.draw_bank,std::chrono::microseconds(250));
        for(unsigned bank=0;bank<2;++bank) {
            bindings[bank]={turn.resources->colors[bank].value,turn.resources->depth.value,
                PSMCT24,PSMZ16S,turn.resources->spec.width,turn.resources->spec.height};
        }
        hw::scene_display_bindings(turn.resources,bindings);
    }
    publish_target(bindings[turn.draw_bank],turn.viewport,turn.clear,turn.initializing,true);
}

void publish_surface(const ::at1::surface_resources::Turn &turn) {
    if(!::at1::surface_resources::valid(turn) || turn.restore_display)
        throw std::logic_error("invalid native offscreen resource");
    const auto &r=*turn.resources;
    using C=::at1::display_resources::ColorFormat;
    using D=::at1::display_resources::DepthFormat;
    const auto color=r.spec.color==C::rgba8 ? PSMCT32 : r.spec.color==C::rgb8 ? PSMCT24 : PSMCT16;
    const auto depth=r.spec.depth==D::unsigned32 ? PSMZ32 : r.spec.depth==D::unsigned24 ? PSMZ24 : PSMZ16S;
    const hw::SceneSurfaceBinding binding{r.color.value,r.depth.value,color,depth,r.spec.width,r.spec.height,false};
    hw::scene_surface_binding(binding);
    publish_target(binding,turn.viewport,turn.clear,turn.initializing,false);
    hw::scene_surface_owner(binding.color,turn.resources);
}

bool draw_authored_scene(std::shared_ptr<const ::at1::effect_author::Group> group,std::uint64_t source,std::uint64_t ticket,at1_authored_effect_ingress::Target destination) {
    if (!destination || !g_pc_scene || g_mode==Mode::off || !group || group->surfaces.empty()) return false;
    const auto &clip=group->surfaces.front().clip;
    if (!clip.width || !clip.height) return false;
    const bool trace=hitch_history::enabled();
    // Complete preceding native batches before appending the authored group.
    if (!g_batch.prims.empty()) {
        const hitch_history::Scope prior(trace ? "hse-admission-prior-batch" : nullptr,"graphics",
            source,ticket,g_batch.prims.size());
        flush_all();
    }
    hw::scene_position(static_cast<std::uint32_t>(g_commands.size()));
    const auto target=[&] {
        const hitch_history::Scope acquire(trace ? "hse-admission-attachment" : nullptr,"graphics",source,ticket);
        return hw::scene_attachment(clip.width,clip.height,destination.color,destination.depth);
    }();
    return hw::append_authored_scene(target,std::move(group),source,ticket);
}

SourceProgress flush_until(PresentationClock::time_point deadline,std::uint64_t intervals) {
    if (g_mode == Mode::off) return SourceProgress::complete;
    flush_all();
    if (auto progress=submit_until(deadline); progress!=SourceProgress::complete)return progress;
    g_hd.publish_ready(intervals);
    wt::frame(intervals);

    if (g_hd.enabled() && render_source_frame() % 300 == 0) g_hd.report();

    if (g_batch_log) {
        std::uint32_t runs = 0, prims = 0;
        for (int w = 0; w < kWhys; ++w) runs += g_why_runs[w], prims += g_why_prims[w];
        if (runs) {
            std::fprintf(stderr, "[batch] frame %llu: %u runs, %u shapes, ended by:", static_cast<unsigned long long>(render_source_frame()), runs, prims);
            for (int w = 0; w < kWhys; ++w)
                if (g_why_runs[w]) std::fprintf(stderr, " %s %u (%u shapes)", kWhyName[w], g_why_runs[w], g_why_prims[w]);
            std::fprintf(stderr, "\n");
        }
        for (int w = 0; w < kWhys; ++w) g_why_runs[w] = g_why_prims[w] = 0;
    }
    return SourceProgress::complete;
}

void flush() {
    flush_until(PresentationClock::time_point::max());
}

void service_capture_readbacks() {
    // The returned handoff receipt transfers the submission registry back to
    // the render owner. Never visit it concurrently with post::run.
    if(g_device && post::try_idle())g_live_submissions.service_captures();
}

void wait_idle() {
    flush_all();
    submit();
    post::drain();
    const auto submission=g_live_submissions.last;
    if (submission) at1VkDevicePoll(g_device,true,&submission);
    require_live_device();
    g_live_submissions.collect();
}

#include "native_surface_capture.inc"

void stats() {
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
        std::fprintf(stderr,"[native-hd-gpu] resident_hits=%llu cold_uploads=%llu host_upload_bytes_skipped=%llu\n",
            static_cast<unsigned long long>(resident_hits),static_cast<unsigned long long>(resident_cold),
            static_cast<unsigned long long>(resident_skipped));
    std::fprintf(stderr, "[gpu] %llu submits, dispatches:", static_cast<unsigned long long>(g_submits));
    for (int i = 0; i < kPipelines; ++i) std::fprintf(stderr, " %s %llu", kEntryPoints[i], static_cast<unsigned long long>(g_dispatches[i]));
    std::fprintf(stderr, "\n");
    std::fprintf(stderr, "[gpu] live submission limit=%u capture limit=%u oldest-fence waits=%llu partial-completions=%llu\n",
                 LiveSubmissions::limit, LiveSubmissions::capture_limit,
                 static_cast<unsigned long long>(g_live_submissions.waits.load(std::memory_order_relaxed)),
                 static_cast<unsigned long long>(g_live_submissions.partial_retirements.load(std::memory_order_relaxed)));
    std::fprintf(stderr, "[gpu] mipmaps: %llu setups (%llu shapes) read levels above 0, %llu setups (%llu shapes) only pick the filter per pixel\n",
                 static_cast<unsigned long long>(g_mip_setups), static_cast<unsigned long long>(g_mip_shapes), static_cast<unsigned long long>(g_filter_setups),
                 static_cast<unsigned long long>(g_filter_shapes));
}

namespace {
void collect_display() {
    if (!surface_worker) return;
    const auto result=surface_worker->take_completion();
    // No other visual turn can reuse this output or acquire another drawable
    // until its WSI receipt is collected. FIFO may replace the selected scene.
    if (!display_receipt.index && g_present_inflight.load(std::memory_order_acquire)) {
        if (const auto index=surface_worker->admission()) {
            display_receipt.index=index;
            g_window_payload_pool.submitted(index);
            if (display_receipt.recording.slot)
                visual::output->submitted(display_receipt.recording,{g_live_submissions.epoch,index});
            display_receipt.recording={};
        }
    }
    if (!result) return;
    auto image=std::exchange(display_receipt,{});
    image.submitted=result->submitted;
    const auto frame=native_pointer_source_frame(image.visible);
    const bool shown=require_presented(result->status,"visual",frame);
    const scene_trace::Scope trace_scope(frame,image.epoch,image.output);
    if(scene_trace::observing()) {
        const auto ns=[](auto value) {
            return scene_trace::ns(std::chrono::duration_cast<std::chrono::nanoseconds>(value.time_since_epoch()).count());
        };
        scene_trace::graphics(scene_trace::Stage::present,
            {image.index,ns(image.submitted),ns(result->returned),unsigned(result->status),shown,result->retired});
    }
    if(auto *journal=host_presentation::visual_journal()) {
        const auto ns=[](auto value) {return std::chrono::duration_cast<std::chrono::nanoseconds>(value.time_since_epoch()).count();};
        host_presentation::VisualSample sample{image.output,frame,image.epoch,image.content,image.index,image.game_ns,
            ns(image.begin),ns(image.submitted),ns(result->returned),shown,image.thread_cpu_ns,result->native_record_cpu_ns};
        sample.shown_source(result->retired, native_pointer_source_timeline(image.visible),
                            image.timing.frame, image.timing.epoch, ns(image.timing.ready));
        journal->push(sample);
    }
    acknowledge_present(image,shown,*result);
    if (shown) {
        ++visual::shown;
        session_timing::session.visual_presented(image.output,image.epoch,image.content,image.submitted,result->returned);
    }
    if (g_present_capture.pending()) g_present_capture.complete(g_device,image.index,shown);
}

void drain_surface() {
    if (!surface_worker) return;
    surface_worker->wait();
    collect_display();
    surface_worker->discard_acquisition();
}
}

static At1VkTextureFormat preferred_surface_format(std::span<const At1VkTextureFormat> formats) {
    for (const auto format:formats)
        if (format==At1VkTextureFormat_BGRA8Unorm || format==At1VkTextureFormat_RGBA8Unorm) return format;
    return formats.front(); // surface_capabilities ensures a nonempty list
}

// The acquired image and the swapchain are WSI resources. Source ingress
// only needs the desired geometry and never waits for either operation.
static void request_drawable_configuration() {
    const auto aspect = ::at1::camera::drawable_aspect(int(g_surface_width), int(g_surface_height), g_options.widescreen);
    ::at1::camera::request_aspect(aspect);
    request_surface_recovery(SurfaceRecovery::swapchain);
}

static void collect_surface_replacement() {
    if (!surface_worker) return;
    const auto replacement = surface_worker->take_replacement();
    if (!replacement) return;
    g_surface = *replacement;
    if (!g_surface) {
        ::ps2::terminal_log::report("%s","[gpu] native Vulkan surface recreation failed\n");
        exit_failed_presentation();
    }
    auto caps = AT1_VK_SURFACE_CAPABILITIES_INIT;
    if (!surface_capabilities(g_device, caps)) {
        at1VkSurfaceCapabilitiesFreeMembers(caps);
        ::ps2::terminal_log::report("%s","[gpu] recreated surface is incompatible with the active Vulkan adapter\n");
        exit_failed_presentation();
    }
    g_surface_modes.assign(caps.presentModes, caps.presentModes + caps.presentModeCount);
    if (std::ranges::find(g_surface_modes, g_present_mode) == g_surface_modes.end())
        g_present_mode = choose_surface_mode(g_surface_modes, 0, true);
    const auto formats = std::span(caps.formats, caps.formatCount);
    const auto previous_format = g_surface_format;
    if (std::ranges::find(formats, g_surface_format) == formats.end())
        g_surface_format = preferred_surface_format(formats);
    g_present_capture.configure(caps.usages, g_surface_format);
    at1VkSurfaceCapabilitiesFreeMembers(caps);
    if (g_present_mode == At1VkPresentMode_Undefined || g_surface_format == At1VkTextureFormat_Undefined ||
        (previous_format != g_surface_format && !select_surface_programs())) {
        ::ps2::terminal_log::report("%s","[gpu] recreated surface has no usable presentation program or mode\n");
        exit_failed_presentation();
    }
    request_surface_recovery(SurfaceRecovery::swapchain);
}

static void configure_surface() {
    require_live_device();
    if (surface_worker) {
        // A returned Present still has a receipt until collect_display.
        // Keep the request pending while the driver or its receipt owns WSI.
        if (!surface_worker->can_update()) return;
        if (const auto status = surface_worker->acquired_status()) note_surface_acquire(*status);
    }
    const auto recovery = g_surface_recovery.exchange(SurfaceRecovery::none, std::memory_order_acq_rel);
    if (recovery == SurfaceRecovery::surface) {
        surface_worker->replace(std::exchange(g_surface, nullptr), g_instance, g_native_surface_descriptor,tail_trace::source_frame);
        return;
    }
    if (g_surface_width > g_video_limits.maxTextureDimension2D || g_surface_height > g_video_limits.maxTextureDimension2D) {
        std::fprintf(stderr,"[video] drawable %ux%u exceeds granted maxTextureDimension2D=%u\n",
                     g_surface_width, g_surface_height, g_video_limits.maxTextureDimension2D);
        std::exit(EXIT_FAILURE);
    }
    auto config = AT1_VK_SURFACE_CONFIGURATION_INIT;
    config.device = g_device;
    config.format = g_surface_format;
    config.usage = At1VkTextureUsage_ColorAttachment | g_present_capture.extra_usage();
    config.width = std::max(g_surface_width, 1u);
    config.height = std::max(g_surface_height, 1u);
    config.presentMode = g_present_mode;
    if (g_frame_latency) config.maximumFrameLatency = g_frame_latency;
    if (surface_worker) surface_worker->configure(g_surface, config,tail_trace::source_frame);
    else at1VkSurfaceConfigurePreservingContents(g_surface, &config); // initial attach, before the EE starts
}

const char *present_mode_name(At1VkPresentMode mode) {
    switch (mode) {
    case At1VkPresentMode_Fifo: return "Fifo";
    case At1VkPresentMode_FifoRelaxed: return "FifoRelaxed";
    case At1VkPresentMode_Immediate: return "Immediate";
    case At1VkPresentMode_Mailbox: return "Mailbox";
    default: return "?";
    }
}

// Matches the public player-settings ordinal. Auto never selects an unoffered
// mode. An unavailable preference tolerated at boot remains reversible.
constexpr std::array kWindowPresentModes{At1VkPresentMode_Undefined, At1VkPresentMode_Fifo,
    At1VkPresentMode_Mailbox, At1VkPresentMode_Immediate, At1VkPresentMode_FifoRelaxed};
static At1VkPresentMode choose_surface_mode(std::span<const At1VkPresentMode> modes, int request, bool allow_auto) {
    const auto offered = [&](At1VkPresentMode mode) {
        return std::ranges::find(modes, mode) != modes.end();
    };
    if (request<0 || request>=int(kWindowPresentModes.size())) return At1VkPresentMode_Undefined;
    if (request && offered(kWindowPresentModes[request])) return kWindowPresentModes[request];
    if (request && !allow_auto) return At1VkPresentMode_Undefined;
    // Default never opts into tearing. Immediate and relaxed FIFO remain
    // explicit requests, not a fallback or evidence of physical VRR.
    for (const auto mode:{At1VkPresentMode_Mailbox,At1VkPresentMode_Fifo})
        if (offered(mode)) return mode;
    return At1VkPresentMode_Undefined;
}

static std::uint64_t scene_copy_pitch(native_video::SceneExtent extent) {
    return (std::uint64_t(extent.width)*4+255)&~255ull;
}

static const char *scene_extent_error(native_video::SceneExtent extent) {
    if (!extent.width || !extent.height) return "empty native scene extent";
    if (extent.width>g_video_limits.maxTextureDimension2D || extent.height>g_video_limits.maxTextureDimension2D)
        return "native scene extent exceeds the Vulkan image limit";
    const auto limit=std::min(g_video_limits.maxBufferSize,g_video_limits.maxStorageBufferBindingSize);
    if (scene_copy_pitch(extent)>limit/extent.height) return "native scene copy exceeds the Vulkan buffer limit";
    return nullptr;
}
static bool scene_extent_fits(native_video::SceneExtent extent) { return !scene_extent_error(extent); }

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
    At1VkNativeSurfaceKind kind{};
    switch (target.kind) {
    case SurfaceTarget::Win32: kind = At1VkNativeSurfaceKind_Win32; break;
    case SurfaceTarget::X11: kind = At1VkNativeSurfaceKind_Xlib; break;
    case SurfaceTarget::Xcb: kind = At1VkNativeSurfaceKind_Xcb; break;
    case SurfaceTarget::Wayland: kind = At1VkNativeSurfaceKind_Wayland; break;
    default: return false;
    }
    const At1VkSurfaceDescriptor sd{kind, target.display, target.surface, target.window};
    g_surface = at1VkCreateSurface(g_instance, &sd);
    if (!g_surface) {
        std::fprintf(stderr, "[gpu] surface attach refused: createSurface failed (%ux%u)\n", target.width, target.height);
        return false;
    }
    g_surface_target = target;
    g_native_surface_descriptor = sd;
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
    At1VkSurfaceCapabilities caps = AT1_VK_SURFACE_CAPABILITIES_INIT;
    if (!surface_capabilities(g_device, caps)) {
        at1VkSurfaceCapabilitiesFreeMembers(caps);
        at1VkSurfaceRelease(g_surface);
        g_surface = nullptr;
        return false;
    }
    g_surface_modes.assign(caps.presentModes, caps.presentModes + caps.presentModeCount);
    g_surface_format=preferred_surface_format({caps.formats,caps.formatCount});
    g_present_capture.configure(caps.usages, g_surface_format);
    g_boot_present_request = 0;
    if (std::string want = os::env("PS2_PRESENT_MODE"); !want.empty()) {
        for (char &c : want) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        const At1VkPresentMode asked = want == "fifo" ? At1VkPresentMode_Fifo : want == "relaxed" ? At1VkPresentMode_FifoRelaxed : want == "mailbox" ? At1VkPresentMode_Mailbox : want == "immediate" ? At1VkPresentMode_Immediate : At1VkPresentMode_Undefined;
        g_boot_present_request=int(std::find(kWindowPresentModes.begin(),kWindowPresentModes.end(),asked)-kWindowPresentModes.begin());
        if ((want != "auto" && !g_boot_present_request) ||
            (g_boot_present_request && choose_surface_mode(g_surface_modes,g_boot_present_request,false)==At1VkPresentMode_Undefined))
            std::fprintf(stderr, "[gpu] PS2_PRESENT_MODE=%s unavailable; using Auto policy\n", want.c_str());
    }
    g_present_mode = choose_surface_mode(g_surface_modes,g_boot_present_request,true);
    if (g_present_mode == At1VkPresentMode_Undefined) {
        std::fprintf(stderr, "[gpu] surface attach refused: no supported presentation mode for the request\n");
        at1VkSurfaceCapabilitiesFreeMembers(caps);
        at1VkSurfaceRelease(g_surface);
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
    at1VkSurfaceCapabilitiesFreeMembers(caps);
    if(!select_surface_programs())return false;
    if(!prepare_overlay_resources(1u<<20))return false;
    g_surface_width = target.width;
    g_surface_height = target.height;
    request_drawable_configuration();
    configure_surface();

    return true;
}

void resize_surface(std::uint32_t width, std::uint32_t height) {
    require_live_device();
    if (!has_surface() || (width == g_surface_width && height == g_surface_height)) return;
    if (!width || !height || width > g_video_limits.maxTextureDimension2D || height > g_video_limits.maxTextureDimension2D) {
        std::fprintf(stderr,"[video] declined unsupported resized drawable %ux%u\n",width,height);
        return;
    }
    g_surface_width = width;
    g_surface_height = height;
    request_drawable_configuration();
}

const char *configure_window_video(std::uint32_t width, std::uint32_t height,
                                   int render_percent, int present_mode, int frame_latency) {
    if (!has_surface() || !g_blit || !g_pc_scene || g_device_lost.load(std::memory_order_acquire))
        return "Native renderer unavailable";
    if (!width || !height || width>g_video_limits.maxTextureDimension2D || height>g_video_limits.maxTextureDimension2D)
        return "Drawable exceeds GPU limits";
    int checked=0;
    if (!native_video::render_percent(std::to_string(render_percent).c_str(),checked) || frame_latency<0 || frame_latency>8)
        return "Invalid live presentation setting";
    if (!window_scene_extents_fit(width, height, checked)) return "Render scale exceeds GPU limits";
    const auto mode=choose_surface_mode(g_surface_modes,present_mode,present_mode==g_boot_present_request);
    if (mode==At1VkPresentMode_Undefined) return "Presentation mode not supported by this surface";

    const auto latency=static_cast<std::uint32_t>(frame_latency);
    const bool reconfigure=width!=g_surface_width || height!=g_surface_height || mode!=g_present_mode || latency!=g_frame_latency;
    if (!reconfigure && checked==g_render_percent) return nullptr;
    if (reconfigure) {
        g_surface_width=width; g_surface_height=height; g_present_mode=mode; g_frame_latency=latency;
        request_drawable_configuration();
    }
    g_render_percent=checked;
    const auto view=native_video::fit(int(width),int(height),::at1::camera::drawable_aspect(int(width),int(height),g_options.widescreen));
    const auto goal=native_video::scene_extent(view.width,view.height,checked);
    std::fprintf(stderr,"[video-live] render_percent=%d target=%ux%u mode=%s latency=%u swapchain=%s\n",
        checked,goal.width,goal.height,present_mode_name(mode),latency,reconfigure?"requested":"unchanged");
    return nullptr;
}

bool has_surface() {
    // The native window remains attached to the source even when WSI owns
    // the last reference to its lost VkSurfaceKHR and is replacing it.
    return g_surface || (surface_worker && surface_worker->replacing());
}

const char *acquire_status_name(unsigned status) {
    switch (status) {
    case At1VkSurfaceGetCurrentTextureStatus_SuccessOptimal: return "SuccessOptimal";
    case At1VkSurfaceGetCurrentTextureStatus_SuccessSuboptimal: return "SuccessSuboptimal";
    case At1VkSurfaceGetCurrentTextureStatus_Timeout: return "Timeout";
    case At1VkSurfaceGetCurrentTextureStatus_Outdated: return "Outdated";
    case At1VkSurfaceGetCurrentTextureStatus_Lost: return "Lost";
    case At1VkSurfaceGetCurrentTextureStatus_Error: return "Error";
    case At1VkSurfaceGetCurrentTextureStatus_Occluded: return "Occluded";
    default: return "unknown";
    }
}

// Timeout only means the image or frame slot was still busy. The next
// acquisition can reuse the same swapchain, even after repeated timeouts.
void note_acquire(unsigned status, double ms) {
    note_surface_acquire(status);
    const bool success = status == At1VkSurfaceGetCurrentTextureStatus_SuccessOptimal ||
                         status == At1VkSurfaceGetCurrentTextureStatus_SuccessSuboptimal;
    if (success && ms <= 500.0) return;
    static unsigned problems = 0;
    if (problems < 20 || problems % 100 == 0)
        std::fprintf(stderr, "[present] getting the next screen picture: status %s after %.0f ms (problem %u)\n",
                     acquire_status_name(status), ms, problems + 1);
    ++problems;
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

static void audit_scene(std::uint64_t frame,bool non_movie_source,
                        const native_video::BlitParams &blit,const hw::ScenePicture &scene,const native_video::Rect &rect) {
    const auto &d=scene.detail;
    std::fprintf(stderr, "[at1-scene-audit] frame=%llu route=native raster=%ux%u viewport=%ux%u fitted=%dx%d+%d,%d wide_source=%u detail=%x,%x,%x,%x,%x,%x reason=%s\n",
                 static_cast<unsigned long long>(frame),blit.source_width,blit.source_height,blit.target_width,blit.target_height,
                 rect.width,rect.height,rect.x,rect.y,unsigned(non_movie_source),d[0],d[1],d[2],d[3],d[4],d[5],scene.reason());
}

void finish_source_hud(const at1::hud_source::FrameRoster &hud,bool wide) {
    if (!g_pc_scene) return;
    // Admit the last pending native batch before matching its source proof.
    flush_all();
    hw::scene_finish_hud(hud,wide);
}

void advance_blank_source(::at1::camera::AspectRatio next_aspect) {
    // No source image exists for this marker. Retire the older pending receipt
    // before acknowledging the blank source; it cannot re-admit stale UI.
    if (g_picture.available) {
        suspend_presentation();
        g_picture.available=false;
    }
    if (!g_pc_scene || g_hardware_scene_aspect == next_aspect) return;
    // Finish preceding work in its old chart even if a blank scanout has no
    // picture to seal. The next source must agree with the EE producer.
    flush_all();
    const auto view = native_video::fit(int(g_surface_width),int(g_surface_height),next_aspect);
    auto hardware = native_video::scene_extent(view.width,view.height,g_render_percent);
    if (!scene_extent_fits(hardware)) hardware = {};
    native_scene_extent(0,0,g_dense_logical_w,g_dense_logical_h,g_scene_target_wide,hardware,g_options.widescreen,next_aspect);
}

void seal_pc_scene(PreparedSource &next,const DisplaySource &src,native_video::Rect rect,
                   native_video::BlitParams &blit,std::uint64_t source_frame,bool non_movie_source,
                   bool target_wide,::at1::camera::AspectRatio next_aspect) {
    const bool audit=capture_scene_audit(source_frame);
    const auto fail=[&](const char *reason,const hw::ScenePicture &scene={}) {
        char detail[448];
        std::snprintf(detail,sizeof detail,
            "Native source publication: %s (frame=%llu color=%llu source=%ux%u owner=%llu logical=%ux%u "
            "scene=%ux%u drawable=%ux%u image_limit=%u buffer_limit=%llu)",
            reason,static_cast<unsigned long long>(source_frame),static_cast<unsigned long long>(src.native_color),src.width,src.height,
            static_cast<unsigned long long>(scene.generation),scene.owner_width,scene.owner_height,scene.width,scene.height,
            g_surface_width,g_surface_height,g_video_limits.maxTextureDimension2D,
            static_cast<unsigned long long>(std::min(g_video_limits.maxBufferSize,g_video_limits.maxStorageBufferBindingSize)));
        throw std::logic_error(detail);
    };
    if (!g_pc_scene) fail("native scene recorder is unavailable");
    if (!src.native_color) fail("scanout has no source color identity");
    // The wide aspect classifier is inactive in classic mode. A non-movie
    // classic scanout can still display a fully witnessed menu roster.
    const bool classic=!g_options.widescreen;
    const auto scene=hw::scene_picture({src.native_color,src.width,src.height,source_frame,
        classic && src.projected_scene,classic && !src.movie_observed},non_movie_source,audit);
    if (!scene.selected()) fail(scene.reason(),scene);
    if (const auto error=scene_extent_error({scene.width,scene.height})) fail(error,scene);
    if (!g_blit_layout) fail("presentation descriptor layout is unavailable",scene);
    hw::scene_position(static_cast<std::uint32_t>(g_commands.size()));
    auto owned=hw::scene_seal_texture();
    next.picture.side_balloon=owned.dialogue;
    next.picture.pointer_geometry=owned.geometry;
    next.texture.texture=std::move(owned);
    // The sealed bank keeps the chart in which it was produced.
    next.layout=ps2::renderer::authored_scene::layout.load(std::memory_order_acquire);
    blit.source_width=scene.width;blit.source_height=scene.height;
    if (audit) audit_scene(source_frame,non_movie_source,blit,scene,rect);
    const auto hardware_rect=native_video::fit(int(g_surface_width),int(g_surface_height),next_aspect);
    auto hardware=native_video::scene_extent(hardware_rect.width,hardware_rect.height,g_render_percent);
    if (!scene_extent_fits(hardware)) hardware={};
    const auto size=native_video::scene_extent(rect.width,rect.height,g_render_percent);
    const bool fits=scene_extent_fits(size);
    native_scene_extent(fits?size.width:0,fits?size.height:0,src.width,src.height,
                        target_wide,hardware,g_options.widescreen,next_aspect);
}

void prepare_source(PreparedSource &next,const DisplaySource &src,scene_source::Frame publication,
                    int aspect_override,::at1::camera::AspectRatio next_scene_aspect,
                    const visual_state::CameraFrame &cameras) {
    auto &picture=next.picture;
    const auto frame=std::uint64_t(publication.token);
    const auto source=native_pointer_source(publication.epoch,publication.token);
    const bool same_picture=g_picture.available && source && g_picture.pointer_source==source;
    flush_all();
    const auto encounter_retired=same_picture ? encounter::Retirement{} : encounter::retirements.take(frame);
    const auto encounter_field=encounter_retired.count>=2 && encounter_retired.count<=3
        ? hw::scene_encounter_field(encounter_retired.target.color_resource) : 0;
    const bool requested_wide = aspect_override < 0 ? g_options.widescreen : aspect_override != 0;
    // The current scene was already recorded in this chart. Resizes fit it
    // without changing its projection; only the next scene takes the new chart.
    const auto world_aspect = g_hardware_scene_wide ? g_hardware_scene_aspect : ::at1::camera::wide_aspect;
    const auto source_aspect = requested_wide ? world_aspect : ::at1::camera::classic_aspect;
    auto rect = native_video::fit(int(g_surface_width), int(g_surface_height), source_aspect);
    native_video::BlitParams blit{src.width * g_scale, src.height * g_scale,
                                  static_cast<std::uint32_t>(rect.width), static_cast<std::uint32_t>(rect.height),
                                  native_video::presentation_options(ps2::video_options(), g_render_percent != 0)};
    picture.aspect=source_aspect;
    seal_pc_scene(next,src,rect,blit,frame,aspect_override==1,requested_wide,next_scene_aspect);
    const bool widescreen=requested_wide;
    picture.source_viewport_matches=!widescreen || picture.aspect==::at1::camera::requested_aspect();
    picture.available=true;
    picture.frame=frame;
    picture.scanout_color=src.native_color;
    picture.pointer_source=source;
    picture.publication=publication;
    picture.cameras=cameras;
    if (same_picture) picture.window=g_picture.window;
    g_window_pictures.seal(frame);
    if (!same_picture) {
        const auto display=at1::window_ui::display();
        picture.window={display,g_window_pictures.shown(display),{}};
        const auto &hud=picture.window.layers[0];
        const auto epoch=at1::hud_source::epoch.load(std::memory_order_acquire);
        const encounter::Source field{
            frame,native_pointer_source_timeline(source),epoch,next.texture.texture.encounter_field,
            display,{rect.x,rect.y,int(blit.target_width),int(blit.target_height)},{src.native_color},
            picture.source_viewport_matches && !src.movie_observed &&
                !g_overlay.on && !picture.window.layers[1] && !picture.side_balloon};
        auto preceding=std::exchange(g_pending_encounter_base,{});
        if (preceding.source.applies(field,hud && hud->packet.encounter_base_draws) &&
            (!hud || hud->packet.owner_epoch==epoch))
            picture.window.encounter_base=std::move(preceding.layer);
        if (hud && encounter_field && encounter_field==field.field)
            if (const auto lease=encounter::issue(field,encounter_retired,hud->packet); lease.valid())
                g_pending_encounter_base={lease,hud};
    }
    if (!same_picture && scene_audit_includes(frame)) {
        const auto &hud=picture.window.layers[0];
        std::fprintf(stderr,"[at1-native-hud-seal] frame=%llu scanout=%llu scene=%u wide=%u hud_frame=%llu hud_epoch=%llu encounter_frame=%llu\n",
            static_cast<unsigned long long>(frame),static_cast<unsigned long long>(src.native_color),
            1u,unsigned(widescreen),
            static_cast<unsigned long long>(hud?hud->packet.frame:0),
            static_cast<unsigned long long>(hud?hud->packet.owner_epoch:0),
            static_cast<unsigned long long>(picture.window.encounter_base?picture.window.encounter_base->packet.frame:0));
    }
    picture.widescreen=widescreen;
    picture.blit=blit;
}

SourceProgress publish_source_until(const DisplaySource &src,scene_source::Frame publication,int aspect_override,
                          ::at1::camera::AspectRatio next_scene_aspect,const visual_state::CameraFrame &cameras,
                          const session_timing::SourceReceipt &timing, PresentationClock::time_point deadline) {
    require_live_device();
    if (!prepared_source) {
        // Build the next source-owned tape while the previous command list
        // finishes on the submit worker. This private seal becomes visible
        // only after submit_until admits its ordered resource dependencies.
        prepare_source(prepared_source.emplace(),src,publication,aspect_override,next_scene_aspect,cameras);
        prepared_source->picture.timing=timing;
    }
    if (auto progress=submit_until(deadline); progress!=SourceProgress::complete)return progress;
    auto &next=*prepared_source;
    const auto source=next.picture.pointer_source;
    const bool same_picture=g_picture.available && source && g_picture.pointer_source==source;
    if (!same_picture) {
        g_present_capture.discard(g_picture.capture_frame,"source replaced before capture");
        retire_pending_picture(publication.token);
    }
    g_picture=std::move(next.picture);
    if (next.texture.texture.color==g_scene_texture.texture.color)
        next.texture.group=std::move(g_scene_texture.group);
    g_scene_texture=std::move(next.texture);
    visual::publish(std::move(next.visual));
    prepared_source.reset();
    g_picture.capture_frame=g_present_capture.armed() ? publication.token : 0;
    if (g_picture.capture_frame) g_present_capture.observe_source(g_picture.capture_frame);
    if (g_present_capture.requested(g_picture.capture_frame))
        g_picture.capture_deadline=host_presentation::Clock::now()+std::chrono::seconds(2);
    visual::clock.publish(publication.epoch,publication.time_ns,publication.host_time_ns,publication.period_ns);
    if(scene_trace::observing()) {
        const auto &color=g_scene_texture.texture;
        scene_trace::graphics(scene_trace::Stage::published,
            {scene_trace::ns(publication.time_ns),src.native_color,color.generation,color.color_serial,
             scene_trace::ns(visual::fixed_scene_time.value_or(-1)),bool(color.owner),
             visual::output && bool(visual::output->scene())});
    }
    if (!same_picture) g_pending_present_source.store(source);
    return SourceProgress::complete;
}

namespace {


// A panel resize publishes its new buffer and descriptor together.
struct OverlayAllocation {
    At1VkDescriptorSet group{};
    At1VkBuffer pixels{};
    ~OverlayAllocation() {
        if(group)at1VkDescriptorSetRelease(group);
        if(pixels)at1VkBufferRelease(pixels);
    }
};

At1VkBuffer make_optional_overlay_buffer(std::uint64_t size,At1VkBufferUsage usage) {
    auto desc=AT1_VK_BUFFER_DESCRIPTOR_INIT;
    desc.size=size;desc.usage=usage;
    return at1VkDeviceCreateBuffer(g_device,&desc);
}

bool prepare_overlay_resources(std::uint64_t bytes) {
    if (!g_device || !has_surface() || !g_overlay.pipeline || !bytes) return false;
    const auto limit=std::min(g_video_limits.maxBufferSize,g_video_limits.maxStorageBufferBindingSize);
    if (bytes>limit) return false;
    if (bytes>g_overlay.capacity || !g_overlay.group) {
        // Commit the replacement only when every native resource exists.
        OverlayAllocation pending;
        const auto capacity=std::min(limit,std::max<std::uint64_t>(bytes,1u<<20));
        pending.pixels=make_optional_overlay_buffer(capacity,At1VkBufferUsage_Storage|At1VkBufferUsage_CopyDst);
        if (!pending.pixels) return false;
        At1VkDescriptorSetEntry be[2] = {AT1_VK_DESCRIPTOR_SET_ENTRY_INIT, AT1_VK_DESCRIPTOR_SET_ENTRY_INIT};
        be[0].binding=0;be[0].buffer=pending.pixels;be[0].size=AT1_VK_WHOLE_SIZE;
        be[1].binding=1;be[1].buffer=g_overlay.rect;be[1].size=16;
        auto bd=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
        bd.layout=g_overlay.layout;bd.entryCount=2;bd.entries=be;
        pending.group=at1VkDeviceCreateDescriptorSet(g_device,&bd);
        if (!pending.group) return false;
        std::swap(g_overlay.group,pending.group);
        std::swap(g_overlay.pixels,pending.pixels);
        g_overlay.capacity=capacity;
    }
    return true;
}

}  // namespace

static bool prepare_surface_resources() {
    auto sampler=AT1_VK_SAMPLER_DESCRIPTOR_INIT;
    sampler.minFilter=sampler.magFilter=At1VkFilterMode_Nearest;
    sampler.addressModeU=sampler.addressModeV=At1VkAddressMode_ClampToEdge;
    if(!g_blit_sampler)g_blit_sampler=at1VkDeviceCreateSampler(g_device,&sampler);
    At1VkDescriptorSetLayoutEntry blit[]{
        {0,At1VkShaderStage_Fragment,At1VkDescriptor_Sampler},
        {1,At1VkShaderStage_Vertex|At1VkShaderStage_Fragment,At1VkDescriptor_UniformBuffer},
        {2,At1VkShaderStage_Fragment,At1VkDescriptor_SampledImage},
    };
    auto layout=AT1_VK_DESCRIPTOR_SET_LAYOUT_DESCRIPTOR_INIT;layout.entryCount=std::size(blit);layout.entries=blit;
    if(!g_blit_layout)g_blit_layout=at1VkDeviceCreateDescriptorSetLayout(g_device,&layout);
    At1VkDescriptorSetLayoutEntry overlay[2]={AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT};
    overlay[0].binding=0;overlay[0].visibility=At1VkShaderStage_Fragment;overlay[0].type=At1VkDescriptor_StorageBuffer;
    overlay[1].binding=1;overlay[1].visibility=At1VkShaderStage_Fragment;overlay[1].type=At1VkDescriptor_UniformBuffer;
    layout.entryCount=std::size(overlay);layout.entries=overlay;
    if(!g_overlay.layout)g_overlay.layout=at1VkDeviceCreateDescriptorSetLayout(g_device,&layout);
    if(!g_window_layout)g_window_layout=create_window_layout();
    if(!g_blit_params) {
        g_blit_params=make_buffer(sizeof(native_video::BlitUniform),At1VkBufferUsage_Uniform|At1VkBufferUsage_CopyDst);
        post::g_blit_valid=false;
    }
    if(!g_overlay.rect)g_overlay.rect=make_optional_overlay_buffer(16,At1VkBufferUsage_Uniform|At1VkBufferUsage_CopyDst);
    return g_blit_sampler && g_blit_layout && g_overlay.layout && g_window_layout && g_blit_params && g_overlay.rect;
}

static void release_surface_programs(SurfacePrograms &program) {
    for(auto handle:{program.blit,program.native_size,program.area,program.window,program.overlay})
        if(handle)at1VkRenderPipelineRelease(handle);
}

static bool select_surface_programs() {
    auto program=std::ranges::find(g_surface_programs,g_surface_format,&SurfacePrograms::format);
    if(program==g_surface_programs.end()) {
        const auto started=std::chrono::steady_clock::now();
        if(g_surface_programs.empty() && !prepare_surface_resources())return false;
        auto &pending=g_surface_programs.emplace_back(SurfacePrograms{g_surface_format});
        auto blit=std::async(std::launch::async,[&pending] {
            return create_surface_programs(g_blit_shader,At1VkShaderProgram_Blit,g_blit_layout,pending,
                {{"fs",&SurfacePrograms::blit},{"fs_native_size",&SurfacePrograms::native_size},
                 {"fs_area",&SurfacePrograms::area,"vs_area",true}},false);
        });
        auto window=std::async(std::launch::async,[&pending] {
            return create_surface_programs(g_window_shader,At1VkShaderProgram_WindowUi,g_window_layout,pending,{{"fs",&SurfacePrograms::window}},true);
        });
        const bool overlay=create_surface_programs(g_overlay_shader,At1VkShaderProgram_Overlay,g_overlay.layout,pending,{{"fs",&SurfacePrograms::overlay}},true);
        const bool blit_ready=blit.get(),window_ready=window.get();
        if(!blit_ready || !window_ready || !overlay) {
            release_surface_programs(pending);
            g_surface_programs.pop_back();
            return false;
        }
        std::fprintf(stderr,"[gpu] surface programs=%u prepared in %.2f ms\n",4u+bool(pending.area),
            std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-started).count());
        program=std::prev(g_surface_programs.end());
    }
    g_blit=program->blit;g_native_size_blit=program->native_size;g_area_blit=program->area;
    g_window_pipeline=program->window;g_overlay.pipeline=program->overlay;
    return true;
}

void set_overlay(const std::uint32_t *rgba, std::uint32_t width, std::uint32_t height, std::uint32_t x, std::uint32_t y) {
    // Only visual recording consumes the overlay. Its previous reads were
    // submitted on this owner, and Vulkan orders staged writes to those
    // buffers before their next reader. Source submission has no overlay lease.
    const auto hide = [] {
        g_overlay.on=false;
    };
    if (!rgba || !width || !height || !has_surface()) { hide(); return; }
    const auto limit=std::min(g_video_limits.maxBufferSize,g_video_limits.maxStorageBufferBindingSize);
    const auto texels=std::uint64_t(width)*height;
    if (texels>limit/4) { hide(); return; }
    const std::uint64_t bytes=texels*4;
    if (!prepare_overlay_resources(bytes)) { hide(); return; }
    at1VkUploadBuffer(g_device,g_overlay.pixels,0,rgba,bytes);
    const std::uint32_t rect[4]={x,y,width,height};
    at1VkUploadBuffer(g_device,g_overlay.rect,0,rect,sizeof rect);
    at1::VisualContent content;
    content.add(rect);content.bytes(std::as_bytes(std::span(rgba,std::size_t(texels))));
    g_overlay.content_key=content.key();
    g_overlay.x=x;g_overlay.y=y;g_overlay.width=width;g_overlay.height=height;
    g_overlay.on=true;
}

void suspend_presentation() {
    submission_turns.cancel(SubmissionTurns::Work::visual);
    if (surface_worker) surface_worker->retire_receipt();
    if (const auto source=g_inflight_present_source.exchange(0)) native_pointer_presented(source,false);
    desktop_input::pointer_bridge().forget_scene();
    at1::window_ui::reset_presented();
    g_present_capture.discard(g_picture.capture_frame,"presentation suspended");
    g_picture.capture_deadline={};
    retire_pending_picture();
    visual::clock.running(false);
    collect_display();
}

void reset_presentation() {
    submission_turns={};
    if(source_stage!=SourceStage::unprepared)submit();
    suspend_presentation();
    post::drain();
    collect_display();
    visual::reset();
    g_picture={};
    g_scene_texture={};
    prepared_source.reset();
    g_window_pictures.reset();
    g_window_payload_pool.clear();
    g_hud_builder.reset();
    g_pending_encounter_base={};
    encounter::retirements={};
    if (g_pc_scene) hw::scene_reset();
}

void start_presentation(void (*wake_render)(), void (*dispatch_sent_messages)()) {
    if (surface_worker) stop_presentation();
    reset_presentation();
    hw::scene_visual_reset();
    visual_uploads=std::make_unique<::at1::vulkan::UploadStream>(g_device);
    post::render_wake=wake_render;
    surface_worker=std::make_unique<SurfaceWorker>(wake_render,dispatch_sent_messages);
}

void stop_presentation() {
    drain_surface();
    collect_surface_replacement();
    post::drain();
    surface_worker.reset();
    visual_uploads.reset();
    post::render_wake=nullptr;
    g_present_capture.discard_all("presentation stopped");
}

void set_visual_running(bool running) { visual::clock.running(running); }

bool scheduled_picture_available() {
    return surface_worker && g_picture.available && has_surface() && g_surface_width && g_surface_height &&
        !g_device_lost.load(std::memory_order_acquire);
}

bool waiting_for_surface() { return surface_worker && surface_worker->busy(); }

bool capture_source_pending() {
    // No work, waits or clock reads in ordinary play. A selected source owns
    // its immutable display fields until its normal deadline succeeds, or the
    // bounded diagnostic hold is cancelled. The host continues polling while
    // the native queue pauses; this is never a wait inside source ingest.
    if (!surface_worker || !g_picture.available ||
        g_picture.capture_deadline == host_presentation::Clock::time_point{} ||
        g_device_lost.load(std::memory_order_acquire)) return false;
    collect_display();
    if (!has_surface() || !g_surface_width || !g_surface_height)
        g_present_capture.discard(g_picture.capture_frame, "drawable unavailable");
    else if (host_presentation::Clock::now() >= g_picture.capture_deadline)
        g_present_capture.discard(g_picture.capture_frame, "presentation deadline timed out");
    if (g_present_capture.requested(g_picture.capture_frame)) return true;
    g_picture.capture_deadline = {};
    return false;
}

namespace {
native_video::BlitParams retained_blit_params(const RetainedPicture &picture,At1VkTexture drawable) {
    const auto rect=native_video::fit(int(at1VkTextureGetWidth(drawable)),int(at1VkTextureGetHeight(drawable)),picture.aspect);
    auto params=picture.blit;
    params.target_width=static_cast<std::uint32_t>(rect.width);
    params.target_height=static_cast<std::uint32_t>(rect.height);
    params.options=native_video::presentation_options(ps2::video_options(),g_render_percent!=0);
    return params;
}
} // namespace

PictureAdmission present_scheduled_picture() {
    require_live_device();
    collect_display();
    collect_surface_replacement();
    if (surface_worker && surface_recovery_pending()) {
        submission_turns.cancel(SubmissionTurns::Work::visual);
        configure_surface();
        return PictureAdmission::pending;
    }
    if (!scheduled_picture_available()) {
        submission_turns.cancel(SubmissionTurns::Work::visual);
        return PictureAdmission::no_work;
    }
    if (g_present_inflight.load(std::memory_order_acquire)) return PictureAdmission::pending;
    surface_worker->acquire(g_surface);
    if (!host_presentation::boundary.ready()) {
        submission_turns.cancel(SubmissionTurns::Work::visual);
        return PictureAdmission::deferred;
    }
    if (surface_worker->busy() || !can_record(SubmissionTurns::Work::visual))
        return PictureAdmission::pending;
    const bool exact_time=g_present_capture.requested(g_picture.capture_frame);
    auto scene=visual::output ? visual::output->scene() : nullptr;
    VisualSceneOutput::Slot *slot=nullptr;
    // A static scene whose source reader already forced the raster keeps its
    // color lease. Present those exact pixels with the ordinary window layers.
    if (scene && (!g_scene_texture.texture.owner || g_scene_texture.source_recording)) {
        if (!visual::clock.available()) return PictureAdmission::pending;
        slot=visual::output->prepare(visual::completed(),make_blit_group);
        if (!slot) {
            const auto submitted=post::try_idle() ? g_live_submissions.last :
                post::g_state->previous_fence.load(std::memory_order_acquire);
            const auto complete=at1VkDeviceObserveCompletedPrefix(g_device,submitted);
            require_live_device();
            slot=visual::output->prepare({g_live_submissions.epoch,complete},make_blit_group);
            if (!slot) return PictureAdmission::pending;
        }
    }
    const auto acquisition=surface_worker->take_image();
    if (!acquisition) return PictureAdmission::pending;
    const auto drawable=acquisition->image;
    require_live_device();
    note_acquire(drawable.status,
        std::chrono::duration<double,std::milli>(acquisition->elapsed).count());
    if (!drawable.texture || (drawable.status!=At1VkSurfaceGetCurrentTextureStatus_SuccessOptimal &&
                              drawable.status!=At1VkSurfaceGetCurrentTextureStatus_SuccessSuboptimal)) {
        if (drawable.texture) surface_worker->discard(drawable.texture);
        host_presentation::completed(false);
        return PictureAdmission::rejected;
    }
    if (!host_presentation::boundary.begin()) {
        surface_worker->discard(drawable.texture);
        return PictureAdmission::deferred;
    }
    // Sample after drawable acquisition so a blocking FIFO wait never makes
    // the camera/pose older before recording starts. There is one sampled
    // game time for the complete image, including all skeleton joints.
    const scene_trace::Scope trace_scope(g_picture.frame,g_picture.publication.epoch,visual::rendered+1);
    const auto previous_sample=visual::clock.last_sample_ns();
    const auto sample_host=PresentationClock::now();
    const auto sample=visual::clock.sample(sample_host,!exact_time);
    const auto scene_time=visual::fixed_scene_time.value_or(sample.time_ns);
    if(scene_trace::observing())
        scene_trace::graphics(scene_trace::Stage::clock,{scene_trace::ns(previous_sample),scene_trace::ns(sample.time_ns),
            scene_trace::ns(scene_time),scene_trace::ns(g_picture.publication.time_ns),
            scene_trace::ns(std::chrono::duration_cast<std::chrono::nanoseconds>(sample_host.time_since_epoch()).count()),
            bool(visual::fixed_scene_time),exact_time});
    // The reuse check and final recording observe the same sealed owners.
    // A fixed physical surface supplies its own authored camera bindings.
    ps2::visual_state::SceneSampleScope sample_scope(&visual::scene_sampler,true,
        visual::fixed_scene_time ? std::span<const visual_state::CameraBinding>{} : g_picture.cameras.view(),
        {},scene_time,visual::fixed_scene_time ? visual_state::SceneHistory::authored :
                                              visual_state::SceneHistory::visual);
    const auto encode_begin=PresentationClock::now();
    const double cpu_begin_ms=host_presentation::visual_journal() ? hitch::thread_cpu_ms() : 0.;
    const bool allow_reuse=!exact_time && !g_present_capture.armed() && !tail_trace::range().first;
    const auto source_sample=allow_reuse && scene && g_scene_texture.source_recording
        ? scene->reuse_recording(*scene,*g_scene_texture.source_recording,scene_time) : std::nullopt;
    if (source_sample) slot=nullptr;
    const auto reused=slot && allow_reuse ? visual::output->reuse(visual::completed(),scene_time) : std::nullopt;
    if (reused) slot=reused->slot;
    using Encoder=std::unique_ptr<std::remove_pointer_t<At1VkEncoder>,void(*)(At1VkEncoder)>;
    Encoder image_encoder(at1VkBeginDeferredEncoding(g_device),draw_trace::release);
    if (!image_encoder || !at1VkEncoderSealPendingUploads(image_encoder.get()))
        throw std::runtime_error("cannot capture visual recording dependencies");
    if (pass_timing_enabled())
        at1VkEncoderInsertDebugMarker(image_encoder.get(),view("at1-timing:visual-picture"));
    auto uploads=visual_uploads->record(image_encoder.get());
    const auto group=slot ? slot->group : g_scene_texture.group.get();
    if (!group) throw std::runtime_error("visual presentation has no sampled image");
    if (slot && !reused)
        visual::output->record(*slot,visual::completed(),scene_time,image_encoder.get(),
            allow_reuse);
    const auto params=retained_blit_params(g_picture,drawable.texture);
    post::write_picture_uniform(params);
    const auto painted=source_sample ? *source_sample : reused ? reused->sample : slot ? scene->recorded_sample(*slot->target,scene_time) :
        ::at1::vulkan_scene::VisualReuse{g_scene_texture.content,{}};
    auto content=painted.content;
    const auto bounds=slot ? visual::output->black_content_bounds(*slot,bool(reused),params.source_width,params.source_height) : std::nullopt;
    if(slot && !reused) {
        slot->base_paint_serial=slot->paint_serial;
        slot->paint_serial=visual::rendered+1;
        slot->changed_pixels=scene->changed_bounds(*slot->target);
    }
    const auto receipts=encode_picture(image_encoder.get(),drawable.texture,g_picture,params,group,content,bounds,slot);
    if(scene_trace::observing())
        scene_trace::graphics(scene_trace::Stage::output,
            {scene_trace::ns(slot || source_sample || visual::fixed_scene_time ? scene_time : -1),g_picture.scanout_color,
             slot ? slot->target->generation() : g_scene_texture.texture.generation,slot ? slot->paint_serial : 0,
             slot ? slot->base_paint_serial : 0,painted.content,content,bool(reused || source_sample),bool(source_sample),
             g_scene_texture.texture.color_serial});
    uploads.seal();
    const auto pending=g_pending_present_source.exchange(0);
    desktop_input::VisualCamera camera;
    if (const auto &sampled=painted.camera)
        camera={sampled->identity,sampled->generation,sampled->source_sample,sampled->world_to_screen,sampled->x_scale};
    g_inflight_present_source.store(pending);
    g_present_inflight.store(true);
    surface_worker->begin_submission(g_surface,drawable.texture);
    post::submit_visual(image_encoder.release(),g_picture.frame,
        {visual::rendered+1,sample.epoch,sample.time_ns,encode_begin,bool(reused || source_sample),surface_worker.get()});
    const double cpu_end_ms=cpu_begin_ms > 0. ? hitch::thread_cpu_ms() : 0.;
    ++visual::rendered;
    visual::reused_scene+=bool(reused || source_sample);
    ++g_submits;
    display_receipt={g_picture.pointer_source,pending,visual::rendered,sample.epoch,content,0,sample.time_ns,
        camera,receipts,g_picture.source_viewport_matches,g_picture.side_balloon,g_picture.pointer_geometry,
        encode_begin,{}, cpu_begin_ms > 0. && cpu_end_ms >= cpu_begin_ms
            ? static_cast<std::int64_t>((cpu_end_ms-cpu_begin_ms)*1e6) : -1, g_picture.timing,
        slot ? visual::output->submission(*slot,bool(reused)) : VisualSceneOutput::Submission{}};
    return PictureAdmission::admitted;
}

#ifdef _WIN32
void save_vulkan_pipeline_cache() {
    if (g_save_vulkan_pipeline_cache && g_device && !g_device_lost.load(std::memory_order_acquire))
        vulkan_pipeline_cache::save(g_device);
}
#endif

void finish_visual_output() {
    host_presentation::finish_visual_journal();
    scene_trace::finish(stderr);
    std::fprintf(stderr,"[visual-output] evaluated=%llu presented=%llu owner_history_ns=%lld scene_reused=%llu\n",
        static_cast<unsigned long long>(visual::rendered),static_cast<unsigned long long>(visual::shown),
        static_cast<long long>(visual::clock.history_ns()),static_cast<unsigned long long>(visual::reused_scene));
}

bool display(const DisplaySource &src,std::vector<std::uint32_t> &rgba,std::uint32_t &width,std::uint32_t &height) {
    flush_all();
    const auto picture=hw::scene_read_color(src.native_color);
    // A diagnostic can still name the last displayed surface after a state
    // replacement has retired its resource. Report no image to that caller.
    if(picture) {
        width=picture.width;height=picture.height;
        if(read_native_surface_pixels(picture.color,width,height,At1VkTextureAspect_All,rgba))return true;
    }
    rgba.clear();width=height=0;return false;
}

static void shutdown_native(bool process_exit) noexcept {
    if (!g_device) return;
    stop_presentation();
    at1VkDevicePoll(g_device,true,nullptr);

    visual::reset();
    visual::output.reset();
    retire_pending_picture();
    g_scene_texture={};
    prepared_source.reset();
    g_picture={};
    g_pending_encounter_base={};
    g_window_pictures.reset();
    g_window_payload_pool.clear();
    g_display_resources.reset();
    g_surface_readbacks={};
    g_band_image={};
    g_capture_readback.reset();
    g_layered_ink={};
    reset_batch();
    if (g_present_capture.pending()) g_present_capture.complete(g_device,0,false);
    g_present_capture.discard_all("renderer stopped");
    hw::authored_scene_device_reset();
    hw::scene_shutdown(!process_exit);
    reset_native_images();
    g_capture_readback.close_releases();

    const auto release=[](auto &handle,auto destroy) {
        if (handle) destroy(std::exchange(handle,nullptr));
    };
    for(auto &program:g_surface_programs)release_surface_programs(program);
    for(auto *shader:{&g_blit_shader,&g_window_shader,&g_overlay_shader}) {
        release(shader->layout,at1VkPipelineLayoutRelease);
        release(shader->module,at1VkShaderModuleRelease);
    }
    g_surface_programs.clear();g_blit=g_native_size_blit=g_area_blit=g_window_pipeline=g_overlay.pipeline=nullptr;
    release(g_overlay.group,at1VkDescriptorSetRelease);
    release(g_overlay.layout,at1VkDescriptorSetLayoutRelease);
    release(g_overlay.pixels,at1VkBufferRelease);
    release(g_overlay.rect,at1VkBufferRelease);
    release(g_window_layout,at1VkDescriptorSetLayoutRelease);
    release(g_blit_layout,at1VkDescriptorSetLayoutRelease);
    release(g_blit_sampler,at1VkSamplerRelease);
    release(g_blit_params,at1VkBufferRelease);
    release(g_group,at1VkDescriptorSetRelease);
    release(g_layout,at1VkDescriptorSetLayoutRelease);
    for (auto *buffer:{&g_params,&g_data,&g_cache}) release(*buffer,at1VkBufferRelease);
    if (g_surface) at1VkSurfaceUnconfigure(g_surface);
    release(g_surface,at1VkSurfaceRelease);
    at1VkFinishQueueTiming(g_device);
    release(g_device,at1VkDeviceRelease);
    release(g_instance,at1VkInstanceRelease);
    g_pc_scene=false;
    g_mode=g_current_mode=Mode::off;
}

void shutdown() noexcept { shutdown_native(false); }

}
