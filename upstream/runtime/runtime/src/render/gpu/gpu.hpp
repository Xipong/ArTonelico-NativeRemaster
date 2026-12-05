#pragma once
#include "at1_dialogue_scene.hpp"
#include "at1_hud_source.hpp"
#include "at1_native_capture.hpp"

#include "../renderer.hpp"

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include "at1_camera_projection.hpp"
#include "at1_scene_source.hpp"
#include <span>
#include <vector>
#include "at1_native_ui.hpp"
#include "at1_window_ui.hpp"

namespace at1::hd { struct Image; }
namespace ps2::at1_tim2_transfer { struct SourceIdentity; struct Upload; }
namespace at1::surface_resources { struct Turn; }
namespace at1::display_resources { struct Turn; struct CaptureSpan; }
namespace ps2::state { class Stream; }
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

enum class Mode { off, primary };

struct DisplaySource {
    std::uint64_t native_color{};
    std::uint32_t width{},height{};
    bool movie_observed=false;
};

struct SurfaceTarget {
    enum Kind { X11, Wayland, Win32, Xcb } kind;
    void *display;
    std::uint64_t window;
    void *surface;
    std::uint32_t width, height;
};

extern Mode g_current_mode;  // set by init(); read through mode() on every shape, so it is not a call
inline Mode mode() { return g_current_mode; }
bool init(Mode m, const SurfaceTarget *target = nullptr);
// Render owner after producers stop; also registered after Vulkan startup.
void shutdown() noexcept;
void draw(const State &s, const Vertex *v, int count, const at1::hud_source::TextureSource &image, std::uint32_t sample_u=0);
void draw_raster_band(const State &,const Vertex *,const ::at1::display_resources::RasterBand &);
std::optional<scene_source::RoomViewport> room_viewport(const Context &);
// Direct, ordered source object: transforms/camera never rebuild local vertices.
void draw_world_geometry(const MaterialState &,scene_source::WorldDraw,const scene_source::Camera *camera=nullptr,
                         std::optional<std::uint64_t> frame=std::nullopt,const scene_source::WorldActorPose *actor=nullptr,
                         const scene_source::WorldRoomView *room=nullptr,std::uint64_t texture_surface=0);
void retire_world_geometry(std::uint32_t begin,std::uint32_t bytes,scene_source::VisualTime retired={});
void prepare_world_geometry(const scene_source::WorldMeshResource &);
void prepare_world_geometry_batch(std::span<const scene_source::WorldMeshResource>);
void prepare_world_uv(const std::shared_ptr<scene_source::WorldUvValue> &);
bool resolve_world_uv(std::span<const std::shared_ptr<scene_source::WorldUvValue>>,
                      std::span<std::array<std::uint32_t,2>>);
// Append an already authored group to this native scene position. This
// returns staging success, not permission to replace calls to the old author.
bool draw_authored_scene(const ::at1::effect_author::Group &);
// Render owner: atomic admission, owned canvas copy, ordered framebuffer write.
bool dialogue_scope(at1::dialogue_scene::Edge edge,const at1::dialogue_scene::Ticket &ticket);
bool draw_native_ui(const at1::native_ui::CanvasTarget &, const at1::native_ui::Canvas &, const char **reason = nullptr);
bool draw_battle_numbers(const at1::native_ui::CanvasTarget &, const at1::battle_numbers::Draw &, const char **reason = nullptr);
// Render owner: owned full-window layer, sealed only with its exact source frame.
bool draw_window_ui(const at1::window_ui::Canvas &, const char **reason = nullptr);
bool prepend_authored_hud(const at1::window_ui::Canvas &);
void publish_image(const at1_tim2_transfer::Upload &);
void publish_image(const at1_tim2_transfer::Upload &,std::vector<std::uint32_t> *owned_words);
// Full logical surface update; the native owner preserves its alpha and depth.
void upload_surface_rgb24(std::uint64_t resource,unsigned width,unsigned height,
                          std::span<const std::uint8_t> rgb,bool surround=false,
                          ::at1::display_resources::RasterLease raster={});
void upload_surface_pixels(std::uint64_t resource,unsigned width,unsigned height,
                           std::shared_ptr<const std::vector<std::uint32_t>> pixels,bool surround,
                           ::at1::display_resources::RasterLease raster);
void retire_images(std::uint64_t object);
void publish_display(const ::at1::display_resources::Turn &);
void publish_surface(const ::at1::surface_resources::Turn &);
void restore_display(const ::at1::display_resources::Turn *);
::at1::display_resources::CapturedTiles capture_span(const ::at1::display_resources::CaptureSpan &);
bool select_palette(const scene_source::PaletteSource &);
void image_state(ps2::state::Stream &);
void surface_state(ps2::state::Stream &);
void flush();
void wait_idle();
bool display(const DisplaySource &src, std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height);
bool attach_surface(const SurfaceTarget &target);
void resize_surface(std::uint32_t width, std::uint32_t height);
const char *configure_window_video(std::uint32_t width, std::uint32_t height,
                                   int render_percent, int present_mode, int frame_latency);
bool has_surface();
void advance_blank_source(::at1::camera::AspectRatio next_aspect);
// The bool remains "handled by GPU", not "shown" (an acquire can be dropped).
// Nonzero frame: acknowledge the exact submitted snapshot after native present.
// aspect_override: -1 uses the host preference, 0 uses the original media
// chart, 1 selects the source's native world chart.
// The EE stamps the publication at the source edge. A time of -1 means absent.
bool present(const DisplaySource &src, scene_source::Frame publication = {}, int aspect_override = -1,
             std::optional<::at1::camera::AspectRatio> next_scene_aspect = {},
             const visual_state::CameraFrame *camera_frame = nullptr);
// Render owner only. An open deadline can present with the source submission;
// otherwise ingest and let the independent host deadline pump the retained one.
void set_scheduled_presentation(bool enabled, void (*wake_render)() = nullptr);
void set_scheduled_surface_visible(bool visible);
// The host clock and WSI admit every display invocation identically.
// Source publications update the scene; they do not reserve display turns.
void set_visual_running(bool running);
bool scheduled_picture_available();
enum class PictureAdmission { no_work, deferred, pending, completed, rejected };
using PresentationClock = std::chrono::steady_clock;
PictureAdmission present_scheduled_picture(bool redraw=false);
void finish_visual_output();
#ifdef _WIN32
void save_vulkan_pipeline_cache();
#endif
// Render owner: an explicitly requested source is held for its next normal
// capped present (at most two seconds). Pump host events/presentation before
// consuming more native messages; normal gameplay never takes this barrier.
bool capture_source_pending();
void suspend_presentation(); // drain completion, retire an unseen token; keep pixels for restore
void reset_presentation();   // drain completion, invalidate source/field history
bool present_again();
void stats();

}
