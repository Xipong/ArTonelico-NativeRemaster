#pragma once

// Private state and contracts shared by the display owners in this directory.
// Source recording, submission and presentation retain their original ownership.

#include "at1_scene_epoch.hpp"
#include "at1_field_camera.hpp"
#include "../sprite_texture_bounds.hpp"
#include "../gpu.hpp"
#include "at1_surface_resources.hpp"
#include "ps2/at1_tail_trace.hpp"
#include "ps2/at1_hitch_history.hpp"
#include "ps2/at1_session_timing.hpp"
#include "ps2/at1_draw_trace.hpp"
#include "../hwdraw.hpp"
#include "../visual_scene_output.hpp"
#include "../surface_worker.hpp"
#include "../submission_turns.hpp"
#include "at1/visual_content.hpp"
#include "../../../../../host/visual_clock.hpp"
#include "../../../../../host/visual_timing.hpp"
#include "../native_image_binding.hpp"
#include "at1_tim2_transfer.hpp"
#include "at1_display_resources.hpp"
#include "at1_native_capture.hpp"
#include "at1_projected_strip.hpp"
#include "../native_capture_readback.hpp"
#include "../capture_completion.hpp"
#include "ps2/state.hpp"
#include "ps2/source_frame_range.hpp"
#include "../overlay.hpp"
#include "../setup.hpp"
#include "../at1_hd_textures.hpp"
#include "at1_battle_materials.hpp"
#include "at1_battle_numbers.hpp"
#include "at1_hud_canvas.hpp"
#include "at1_encounter_hud_carry.hpp"
#include "at1_hud_bridge.hpp"
#include "at1_battle_text.hpp"
#include "../replacement_stream.hpp"
#include "ps2/hitch.hpp"
#include "ps2/terminal_log.hpp"
#include "ps2/os.hpp"
#include "ps2/system.hpp"
#include "ps2/video.hpp"
#include "ps2/native_video.hpp"
#include "ps2/native_pointer.hpp"
#include "../../../../../host/desktop_pointer.hpp"
#include "../../../../../host/presentation.hpp"

#include <at1/vulkan.h>
#include <at1/vulkan_upload_stream.hpp>
#include "../present_capture.hpp"
#ifdef _WIN32
#include "../vulkan_pipeline_cache.hpp"
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cctype>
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

namespace ps2::renderer::gpu::detail {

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
};

extern PendingEncounterBase g_pending_encounter_base;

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
};

extern RetainedPicture g_picture;
extern std::unique_ptr<SurfaceWorker> surface_worker;
extern std::atomic<std::uint64_t> g_pending_present_source;

void retire_pending_picture(std::uint64_t replacing = 0);

using WindowReceipts=std::array<at1::window_ui::PresentTicket,2>;

void fail_lost_presentation();

enum Pipeline { kSceneDraw, kNativeUi, kPipelines };

inline constexpr const std::uint32_t kParamStride = 256;

[[noreturn]] void initialization_failure(const char *message);

extern std::uint64_t g_dispatches[kPipelines];
extern std::uint64_t g_submits;
extern std::atomic<bool> g_device_lost;

[[noreturn]] void exit_failed_presentation();

void require_live_device();

bool surface_recovery_pending();

bool require_presented(At1VkStatus status, const char *route, std::uint64_t frame);

extern At1VkInstance g_instance;
extern At1VkSurface g_surface;
extern present_capture::Capture g_present_capture;
extern WindowTarget g_surface_target;
extern std::uint32_t g_surface_width;
extern std::uint32_t g_surface_height;

struct SurfacePrograms {
    At1VkTextureFormat format{};
    At1VkRenderPipeline blit{},native_size{},area{},window{},overlay{};
};

extern std::vector<SurfacePrograms> g_surface_programs;

struct SurfaceShader {
    At1VkShaderModule module{};
    At1VkPipelineLayout layout{};
};

extern SurfaceShader g_blit_shader;
extern SurfaceShader g_window_shader;
extern SurfaceShader g_overlay_shader;
extern At1VkRenderPipeline g_blit;
extern At1VkRenderPipeline g_native_size_blit;
extern At1VkRenderPipeline g_area_blit;
extern At1VkSampler g_blit_sampler;
extern At1VkBuffer g_blit_params;
extern bool g_pc_scene;
extern At1VkDescriptorSetLayout g_blit_layout;

struct ReleaseDescriptor {
    void operator()(At1VkDescriptorSet group) const { at1VkDescriptorSetRelease(group); }
};

struct RetainedSceneTexture {
    hw::SceneTexture texture;
    ::at1::vulkan_scene::VisualTarget::Lease source_recording;
    std::uint64_t content{};
    std::unique_ptr<std::remove_pointer_t<At1VkDescriptorSet>,ReleaseDescriptor> group;
};

extern RetainedSceneTexture g_scene_texture;

// Kept private to the source FIFO until every command preceding its seal is
// recorded. Window output continues to own the previous complete publication.

struct PreparedSource {
    RetainedPicture picture;
    RetainedSceneTexture texture;
    std::optional<hw::VisualPublication> visual;
    std::uint64_t layout{};
};

extern std::optional<PreparedSource> prepared_source;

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
};

extern Overlay g_overlay;

bool prepare_overlay_resources(std::uint64_t bytes);

struct WindowLayer {
    at1::window_ui::Packet packet;
    // Reused with byte/field-identical shown payloads. Source receipt changes
    // alone never create a visual change, and output never scans the atlas.
    std::uint64_t content_revision{};
    std::vector<std::uint64_t> quad_revisions;
    void update_quad_revisions(const at1::window_ui::Packet &next,const WindowLayer *shown,
                               std::uint64_t revision,std::size_t first=0);
    // Presentation tickets belong to a source frame; unchanged GPU data does not.
    struct Payload {
        At1VkDescriptorSet group=nullptr;
        At1VkBuffer surface=nullptr,draws=nullptr,atlas=nullptr;
        std::size_t draw_capacity{},atlas_capacity{};
        ~Payload();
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
        static bool reusable(const Slot &slot,At1VkSubmissionIndex completed);
    public:
        std::shared_ptr<Payload> acquire(std::size_t draws,std::size_t atlas,At1VkSubmissionIndex completed);
        void remember(const std::shared_ptr<Payload> &payload,At1VkSubmissionIndex completed);
        bool exclusive(const std::shared_ptr<const Payload> &payload);
        void record(const Payload *payload);
        void submitted(At1VkSubmissionIndex fence);
        void clear();
    };
};

extern at1::window_ui::Pictures<WindowLayer> g_window_pictures;
extern WindowLayer::Pool g_window_payload_pool;
extern At1VkRenderPipeline g_window_pipeline;
extern At1VkDescriptorSetLayout g_window_layout;
extern std::uint32_t g_scale;
extern int g_render_percent;
extern At1VkDevice g_device;
extern At1VkLimits g_video_limits;
extern At1VkBuffer g_params;
extern At1VkBuffer g_data;
extern std::uint64_t g_params_size;
extern std::uint64_t g_data_size;
extern At1VkDescriptorSetLayout g_layout;
extern At1VkDescriptorSet g_group;

} // namespace ps2::renderer::gpu::detail

namespace ps2::renderer::gpu::detail::wt {

enum Kind { kEncoder, kRenderPass, kWrite, kDrain, kKinds };

extern const bool g_on;
extern std::uint64_t g_ns[kKinds];
extern std::uint64_t g_cpu[kKinds];
extern std::uint64_t g_calls[kKinds];
extern std::uint64_t g_submits;

std::uint64_t cpu_ticks();
double ticks_per_ns();

struct Scope {
    Kind kind;
    std::chrono::steady_clock::time_point from;
    std::uint64_t cpu_from = 0;
    explicit Scope(Kind k);
    ~Scope();
};

// One line per block: wall ms a vblank, the thread's processor ms a vblank (GetThreadTimes / CLOCK_THREAD_CPUTIME_ID), and per kind of call
// "wall/processor ms (calls)" a vblank; the processor part only for the calls that may wait. Own work = thread processor ms - the calls' processor ms.

void frame(std::uint64_t intervals);

void write(At1VkDevice device, At1VkBuffer buffer, std::uint64_t offset, const void *data, std::size_t size);

} // namespace ps2::renderer::gpu::detail::wt

namespace ps2::renderer::gpu::detail {

// Scene operations retain their source-order position. Only the diagnostics
// consume per-pipeline totals after the recording has been submitted.

struct SourceCommands {
    std::uint32_t draws{},canvases{};
    std::uint32_t size() const noexcept { return draws+canvases; }
    bool empty() const noexcept { return draws==0 && canvases==0; }
    void add(Pipeline pipeline) {
        if (pipeline==kSceneDraw) ++draws;
        else ++canvases;
    }
};

extern SourceCommands g_commands;
extern std::vector<std::array<std::uint32_t, kParamStride / 4>> g_param_records;
extern std::vector<std::uint32_t> g_arena;

namespace owned_image=hw::native_image;

extern owned_image::Registry g_native_images;
extern ::at1::display_resources::BandImage g_band_image;

bool is_band_image(const scene_source::ImageSource &key);

extern ::at1::display_resources::Lease g_display_resources;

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

extern std::array<SurfaceReadback, 2> g_surface_readbacks;
extern CaptureReadback g_capture_readback;

void reset_native_images();

owned_image::TextureLease bind_native_image(const std::uint32_t *,const std::uint32_t *,scene_source::ImageSource={},
                                          const scene_source::PaletteSource & = {},
                                          std::span<const scene_source::ImageSource> = {});

void native_scene_extent(std::uint32_t width,std::uint32_t height,
                         std::uint32_t logical_w,std::uint32_t logical_h,bool wide,
                         std::optional<::at1::camera::AspectRatio> aspect={});

} // namespace ps2::renderer::gpu::detail

namespace ps2::renderer::gpu::detail::post {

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

extern State * g_state;
extern void (*render_wake)();

bool try_idle();

void drain();

extern bool g_blit_valid;

} // namespace ps2::renderer::gpu::detail::post

namespace ps2::renderer::gpu::detail {

At1VkStringView view(const char *s);

bool pass_timing_enabled();

// A retained outline tile always has the same packed alpha4 layout. A slot in
// use by this source serial cannot be overwritten before its reads are queued.

class OutlineAtlas {
    using Tile = at1::native_ui::HighGlyph;
    static constexpr unsigned words = sizeof(Tile)/sizeof(std::uint32_t);
    static_assert(sizeof(Tile)%sizeof(std::uint32_t)==0);
    static constexpr unsigned capacity = (16u<<20)/sizeof(Tile);
    struct Slot {
        const Tile *key{};
        std::weak_ptr<const Tile> owner;
        std::uint64_t used{};
    };
    std::array<Slot,capacity> slots_{};
    std::array<Tile,capacity> staged_;
    std::unordered_map<const Tile *,unsigned> index_;
    std::uint64_t first_dirty_{}, next_{};

public:
    static constexpr std::size_t bytes = capacity*sizeof(Tile);

    bool resolve(const std::shared_ptr<const Tile> &tile,std::uint64_t serial,unsigned &offset);

    void upload(At1VkDevice device,At1VkBuffer buffer);

    void reset();
};

extern OutlineAtlas g_outline_atlas;
extern At1VkBuffer g_cache;
extern std::uint64_t g_serial;
extern at1::hd::Consumer g_hd;

namespace battle = ::at1::battle_materials;

void reset_batch();

bool scene_audit_includes(std::uint64_t frame);

void flush_all();

void submit();

void wait_for_readback(At1VkSubmissionIndex producing);

// Observe native owners without changing submission or presentation scheduling.

struct LiveStep {
    using Clock = std::chrono::steady_clock;
    enum Phase { drain, fence, finish, queue, acquire, present, count };
    static constexpr const char *names[]{"drain", "oldest-fence", "finish", "queue", "acquire", "present"};
    static unsigned threshold_ms();
    Phase phase;
    const char *route;
    std::uint64_t frame, commands;
    unsigned queued;
    Clock::time_point start = threshold_ms() ? Clock::now() : Clock::time_point{};
    tail_trace::Scope tail{names[phase],frame,commands,queued};
    hitch_history::Scope history{names[phase], route, frame, commands, queued};
    ~LiveStep();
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
    void service_captures();
    void capture_submitted(At1VkSubmissionIndex fence,const std::shared_ptr<CaptureReadback::Result> &capture);

    void bind_queue();

    void retire_through(At1VkSubmissionIndex index);

    void collect();

    bool available();

    void admit(const char *route = "gpu", std::uint64_t frame = 0);

    At1VkSubmissionIndex submit(At1VkCommandBuffer cmd, const char *route = "gpu", std::uint64_t frame = 0,
                              std::uint64_t commands = 0, SurfaceWorker *surface=nullptr);
    At1VkSubmissionIndex submit(std::span<const At1VkCommandBuffer> batch, const char *route, std::uint64_t frame,
                              std::uint64_t commands = 0, SurfaceWorker *surface=nullptr);
    void poll();
};

extern LiveSubmissions g_live_submissions;
extern SubmissionTurns submission_turns;

bool can_record(SubmissionTurns::Work work);

} // namespace ps2::renderer::gpu::detail

namespace ps2::renderer::gpu::detail::post {

// The render owner publishes picture parameters before recording the reader.
// Reuse the exact queued uniform; compute-only submissions never consume it.

void write_picture_uniform(const native_video::BlitParams &params);

void run(Job &j);

bool try_idle();

void drain();

// The sole producer has already admitted a credit for this encoder.

Job &slot();

void submit_visual(At1VkEncoder encoder,std::uint64_t frame,VisualTurn visual);

} // namespace ps2::renderer::gpu::detail::post

namespace ps2::renderer::gpu::detail {

At1VkBuffer make_buffer(std::uint64_t size, At1VkBufferUsage usage);

void ensure_capacity();

At1VkDescriptorSet make_blit_group(At1VkTexture texture);

} // namespace ps2::renderer::gpu::detail

namespace ps2::renderer::gpu::detail::visual {

extern std::unique_ptr<VisualSceneOutput> output;
extern host_presentation::VisualClock clock;
extern std::optional<std::int64_t> fixed_scene_time;
extern std::uint64_t rendered;
extern std::uint64_t shown;

using Fence=::at1::vulkan_scene::VisualFence;

Fence completed();

void reset();

void publish(std::optional<hw::VisualPublication> publication);

} // namespace ps2::renderer::gpu::detail::visual

namespace ps2::renderer::gpu::detail {

void stage_visual_publication();

SourceProgress submit_until(std::chrono::steady_clock::time_point deadline,CaptureWork *capture=nullptr);

WindowReceipts encode_picture(At1VkEncoder enc,At1VkTexture present_texture,const RetainedPicture &picture,
                              const native_video::BlitParams &params,At1VkDescriptorSet retained_group,
                              std::uint64_t &content_key,std::optional<std::array<unsigned,4>> black_bounds={},
                              const VisualSceneOutput::Slot *slot=nullptr);

// The FIFO head owns these immutable upload rows and the native tape until
// its last operation. A visual turn between prefixes uses its own recording.

enum class SourceStage { unprepared, prepared, uploaded };

extern SourceStage source_stage;

SourceProgress submit_until(PresentationClock::time_point deadline,CaptureWork *capture);

void submit();

// Match native_mip_pick and its conditional second tap. A varying LOD can
// reach the authored ceiling. A fixed LOD reaches only its active taps.

std::uint32_t mip_top_of(const std::uint32_t *mip);

} // namespace ps2::renderer::gpu::detail

namespace ps2::renderer::gpu {

using namespace detail;

extern bool initialized;

bool prepare_surface(const WindowTarget &target);

bool window_scene_extents_fit(std::uint32_t width, std::uint32_t height, int percent);

class SurfaceCapabilities {
    At1VkSurfaceCapabilities value_ = AT1_VK_SURFACE_CAPABILITIES_INIT;

public:
    SurfaceCapabilities() = default;
    SurfaceCapabilities(const SurfaceCapabilities &)=delete;
    ~SurfaceCapabilities();

    bool query();
    std::span<const At1VkTextureFormat> formats() const {return {value_.formats,value_.formatCount};}
    std::span<const At1VkPresentMode> modes() const {return {value_.presentModes,value_.presentModeCount};}
    At1VkTextureUsage usages() const {return value_.usages;}
};

bool init(const WindowTarget *target);

} // namespace ps2::renderer::gpu

namespace ps2::renderer::gpu::detail {

std::shared_ptr<const owned_image::Palette> native_palette_view(
    const std::shared_ptr<const owned_image::Image> &,const scene_source::PaletteSource &);

At1VkDescriptorSetLayout create_window_layout();

} // namespace ps2::renderer::gpu::detail

namespace ps2::renderer::gpu {

using namespace detail;

bool draw_window_ui(const at1::window_ui::Canvas &canvas,const char **reason);

} // namespace ps2::renderer::gpu

namespace ps2::renderer::gpu::detail {

extern at1::ui_canvas::Hud g_hud_builder;

} // namespace ps2::renderer::gpu::detail

namespace ps2::renderer::gpu {

using namespace detail;

void draw(const State &st, const Vertex *v, int count, const at1::hud_source::TextureSource &image, std::uint32_t sample_u);

} // namespace ps2::renderer::gpu

namespace ps2::renderer::gpu::detail {

void reset_native_images();

std::shared_ptr<const owned_image::Palette> native_palette_view(
        const std::shared_ptr<const owned_image::Image> &image,const scene_source::PaletteSource &source);

owned_image::TextureLease bind_native_image(const std::uint32_t *s,const std::uint32_t *mip,scene_source::ImageSource source,
                                           const scene_source::PaletteSource &palette_source,
                                           std::span<const scene_source::ImageSource> mip_sources);

} // namespace ps2::renderer::gpu::detail

namespace ps2::renderer::gpu {

using namespace detail;

void wait_idle();

} // namespace ps2::renderer::gpu

namespace ps2::renderer::gpu::detail {

void collect_display();

} // namespace ps2::renderer::gpu::detail

namespace ps2::renderer::gpu {

using namespace detail;

void collect_surface_replacement();

void configure_surface();

const char *scene_extent_error(native_video::SceneExtent extent);

bool scene_extent_fits(native_video::SceneExtent extent);

bool window_scene_extents_fit(std::uint32_t width, std::uint32_t height, int percent);

// Physical storage belongs to the configured drawable, not to a source DAR,
// guest bank, or proof of initialized pixels. A movie may still leave a real
// classic reader on the other bank; keep its normal clear/admission rules.

bool prepare_surface(const WindowTarget &target);

bool has_surface();

// Timeout only means the image or frame slot was still busy. The next
// acquisition can reuse the same swapchain, even after repeated timeouts.

void note_acquire(unsigned status, double ms);

} // namespace ps2::renderer::gpu

namespace ps2::renderer::gpu::detail {

bool scene_audit_includes(std::uint64_t frame);

At1VkBuffer make_optional_overlay_buffer(std::uint64_t size,At1VkBufferUsage usage);

bool prepare_overlay_resources(std::uint64_t bytes);

} // namespace ps2::renderer::gpu::detail

namespace ps2::renderer::gpu {

using namespace detail;

void release_surface_programs(SurfacePrograms &program);

void suspend_presentation();

void stop_presentation();

bool display(const DisplaySource &src,std::vector<std::uint32_t> &rgba,std::uint32_t &width,std::uint32_t &height);

} // namespace ps2::renderer::gpu

#ifdef _WIN32
namespace ps2::renderer::gpu::detail { extern bool g_save_vulkan_pipeline_cache; }
#endif

namespace ps2::renderer::gpu::detail {
extern std::unique_ptr<::at1::vulkan::UploadStream> visual_uploads;
}
