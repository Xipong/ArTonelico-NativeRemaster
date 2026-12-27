#pragma once
#include "at1_dialogue_scene.hpp"
#include "at1_authored_effect_ingress.hpp"
#include "at1_hud_source.hpp"
#include "ps2/native_pointer.hpp"
#include "at1_native_capture.hpp"

#include "../renderer.hpp"

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include "at1_camera_projection.hpp"
#include "at1_scene_source.hpp"
#include "../world_retirements.hpp"
#include <span>
#include <vector>
#include "at1_native_ui.hpp"
#include "at1_window_ui.hpp"

namespace at1::hd { struct Image; }
namespace ps2::screen_source { struct CaptionPaint; struct EffectGeometry; enum class Projection : std::uint8_t; }
namespace ps2::at1_tim2_transfer { struct Publications; struct Upload; }
namespace at1::surface_resources { struct Turn; }
namespace at1::display_resources { struct Turn; struct CaptureSpan; }
namespace ps2::state { class Stream; }
namespace ps2::session_timing { struct SourceReceipt; }
namespace ps2::visual_state { struct CameraFrame; }
namespace at1::effect_author { struct Group; }
namespace at1::battle_numbers { struct Draw; }

namespace ps2::renderer::gpu {

inline at1::native_ui::CanvasTarget canvas_target(const Context &c) {
    const auto encoding=std::uint32_t(c.frame>>24)&63u;
    if(!c.native_width || !c.native_height || (encoding!=PSMCT24 && encoding!=PSMCT32))return {};
    return {c.native_color,c.native_width,c.native_height,
        unsigned(c.scissor)&2047u,unsigned(c.scissor>>32)&2047u,
        std::min(unsigned(c.scissor>>16)&2047u,c.native_width-1),
        std::min(unsigned(c.scissor>>48)&2047u,c.native_height-1),encoding==PSMCT24};
}

struct DisplaySource {
    std::uint64_t native_color{};
    std::uint32_t width{},height{};
    bool movie_observed=false;
    bool projected_scene=false;
    bool authored_only{};
    at1::hud_source::FieldMarker marker{};
    BattleReceipt battle{};
};

// Published after all native pipelines and resources are ready.
extern bool initialized;
bool init(const WindowTarget *target);
// Render owner after producers stop; also registered after Vulkan startup.
void shutdown() noexcept;
void draw(const State &s, const Vertex *v, int count, const at1::hud_source::TextureSource &image, std::uint64_t sample_bounds=0,
          const screen_source::CaptionPaint *caption=nullptr, screen_source::Projection projection={},
          const std::shared_ptr<const screen_source::EffectGeometry> &effect={},
          std::array<std::uint8_t,3> effect_vertices={0,1,2});
void publish_band_image(const ::at1::display_resources::BandImage &);
void draw_raster_band(const State &,const Vertex *,const ::at1::display_resources::RasterBand &);
std::optional<scene_source::RoomViewport> room_viewport(const Context &);
// Direct, ordered source object: transforms/camera never rebuild local vertices.
void draw_world_geometry(const MaterialState &,scene_source::WorldDraw &&,const scene_source::Camera *camera=nullptr,
                         std::optional<std::uint64_t> frame=std::nullopt,const scene_source::WorldActorPose *actor=nullptr,
                         const scene_source::WorldRoomView *room=nullptr,std::uint64_t texture_surface=0);
inline void draw_world_geometry(const MaterialState &material,const scene_source::WorldDraw &source,
                         const scene_source::Camera *camera=nullptr,std::optional<std::uint64_t> frame=std::nullopt,
                         const scene_source::WorldActorPose *actor=nullptr,const scene_source::WorldRoomView *room=nullptr,
                         std::uint64_t texture_surface=0) {
    draw_world_geometry(material,scene_source::WorldDraw(source),camera,frame,actor,room,texture_surface);
}
// Only call for a sealed WorldBatchLease row and its validated queued camera.
void draw_retained_world_geometry(const MaterialState &,scene_source::WorldDraw &&,const scene_source::Camera &,
                                  std::uint64_t frame,std::uint64_t texture_surface);
void retire_world_geometry(const WorldRetirementLookup &);
void prepare_world_uv(const std::shared_ptr<scene_source::WorldUvValue> &);
// Append an already authored group to this native scene position. This
// returns staging success, not permission to replace calls to the old author.
bool draw_authored_scene(std::shared_ptr<const ::at1::effect_author::Group>,std::uint64_t source,std::uint64_t ticket,at1_authored_effect_ingress::Target);
// Render owner: atomic admission, owned canvas copy, ordered framebuffer write.
bool dialogue_scope(at1::dialogue_scene::Edge edge,const at1::dialogue_scene::Ticket &ticket);
bool draw_native_ui(const at1::native_ui::CanvasTarget &, const at1::native_ui::Canvas &, const char **reason = nullptr);
bool draw_battle_numbers(const at1::native_ui::CanvasTarget &, const at1::battle_numbers::Draw &, const char **reason = nullptr);
// Render owner: owned full-window layer, sealed only with its exact source frame.
bool draw_window_ui(const at1::window_ui::Canvas &);
namespace hw::native_image { class Publication; }
bool publish_image_step(const at1_tim2_transfer::Upload &,std::vector<std::uint32_t> *owned_words,
                        hw::native_image::Publication &,std::vector<std::uint8_t> *owned_bytes=nullptr);
void publish_image(const at1_tim2_transfer::Upload &,std::vector<std::uint32_t> *owned_words=nullptr);
// Full logical surface update; the native owner preserves its alpha and depth.
void upload_surface_pixels(std::uint64_t resource,unsigned width,unsigned height,
                           std::shared_ptr<const std::vector<std::uint32_t>> pixels,bool surround,
                           ::at1::display_resources::RasterLease raster,
                           ::at1::display_resources::RasterGrid grid=::at1::display_resources::RasterGrid::physical);
void retire_images(std::span<const std::uint64_t> objects);
inline void retire_images(std::uint64_t object) {retire_images({&object,1});}
void publish_display(const ::at1::display_resources::Turn &);
void publish_surface(const ::at1::surface_resources::Turn &);
void restore_display(const ::at1::display_resources::Turn *);
::at1::display_resources::CapturedTiles capture_span(const ::at1::display_resources::CaptureSpan &);
bool select_palette(const scene_source::PaletteSource &);
void image_state(ps2::state::Stream &,at1_tim2_transfer::Publications *receipts=nullptr);
void surface_state(ps2::state::Stream &);
enum class SourceProgress { complete, more, waiting_worker, waiting_gpu };
// The FIFO head retains its selected source across visual deadlines and credit waits.
SourceProgress capture_span_until(const ::at1::display_resources::CaptureSpan &,
                                  ::at1::display_resources::RasterLease &selected,
                                  ::at1::display_resources::CapturedTiles &,
                                  std::chrono::steady_clock::time_point deadline);
SourceProgress flush_until(std::chrono::steady_clock::time_point deadline,std::uint64_t intervals=1);
void service_capture_readbacks();
void wait_idle();
// Read the current physical pixels of an exact color owner, not a scanout description.
bool read_surface_color(std::uint64_t color, std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height);
bool attach_surface(const WindowTarget &target);
bool has_surface();
void finish_source_hud(const at1::hud_source::FrameRoster &,bool wide);
bool advance_unshown_source(scene_source::Frame,::at1::camera::AspectRatio);
bool scene_requested();
bool can_defer_writer(scene_source::Frame,::at1::camera::AspectRatio);
void advance_blank_source(::at1::camera::AspectRatio next_aspect);
// Resume the ordered source seal. Only a completed seal publishes the immutable picture.
SourceProgress publish_source_until(const DisplaySource &,scene_source::Frame,int aspect_override,
                          ::at1::camera::AspectRatio next_aspect,const visual_state::CameraFrame &cameras,
                          const session_timing::SourceReceipt &timing,
                          std::chrono::steady_clock::time_point deadline);
void start_presentation(void (*wake_render)(), void (*dispatch_sent_messages)());
void stop_presentation();
void set_visual_running(bool running);
bool scheduled_picture_available();
bool waiting_for_surface();
enum class PictureAdmission { no_work, deferred, pending, admitted, rejected };
using PresentationClock = std::chrono::steady_clock;
// Even when optional recording is deferred, service completions/recovery.
// successor_queued is an explicit recovery-only permission to retire an
// optional selected image before consuming already published successors.
PictureAdmission present_scheduled_picture(bool allow_record = true,bool successor_queued = false);
void finish_visual_output();
#ifdef _WIN32
void save_vulkan_pipeline_cache();
#endif
// Render owner: an explicitly requested source is held for its next normal
// capped present (at most two seconds). Pump host events/presentation before
// consuming more native messages; normal gameplay never takes this barrier.
bool capture_source_pending();
void suspend_presentation(); // retire input immediately and keep the drawable for restore
void reset_presentation();   // invalidate source/field history
void stats();

}
