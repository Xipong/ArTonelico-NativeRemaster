#pragma once

// Private boundary between source admission, ordered consumption and raster state.
// Payload types stay with their producer/consumer; these are the shared owners.
#include "../renderer.hpp"
#include "../authored_scene.hpp"
#include "../queue.hpp"
#include "../gpu/gpu.hpp"
#include "at1_display_resources.hpp"
#include "at1_surface_resources.hpp"
#include "at1_screen_source.hpp"
#include "at1_dialogue_scene.hpp"

#include <atomic>
#include <chrono>
#include <optional>
#include <span>

namespace ps2::at1_geometry { class WorldBatchLease; }

namespace ps2::renderer {
extern std::uint64_t g_render_frame;
void serve_state();

namespace source {
using authored_scene::transport::Delivery;
using SourceDeadline = std::chrono::steady_clock::time_point;

// Render-owner material and surface latches. Only display_control and
// observed_work_end belong to EE; queued messages transfer their immutable values.
struct WorldMaterialBinding {
    scene_source::ImageSource image;
    scene_source::PaletteSource palette;
    std::array<scene_source::ImageSource, 6> mips{};
    std::uint64_t surface{};
    std::shared_ptr<const void> surface_lease;
};
extern std::optional<::at1::display_resources::Turn> g_native_display_control;
extern std::optional<::at1::display_resources::Turn> g_native_display_render;
extern ::at1::surface_resources::Lease g_native_surface;
extern bool g_second_material_context;
extern std::array<WorldMaterialBinding, 2> g_world_material_bindings;
extern std::uint64_t g_primitives;
extern std::atomic<std::uint64_t> reported_primitives;
extern thread_local std::uint64_t last_draw_seal;
extern std::uint64_t observed_work_end;
inline bool gpu_on() { return gpu::initialized; }

void install_consumers();
void finish_field_placements();
void start_ui_storage();
void print_ui_storage_stats();
std::uint64_t graphics_world_epoch();
void consume_world_epoch();
void consume_world_retire(const queue::Header &);
void consume_authored_scene(const queue::Header &);
// Render owner. Set once at a full display turn, stable across budget retries.
extern bool state_only;
extern std::uint64_t replaced_turns;
struct SceneReuse {std::uint64_t layers{},indices{},sprites{};};
extern SceneReuse scene_reuse; // producer only, read after joining EE
void select_scanout(queue::Header &,std::uint64_t through);
Delivery consume_world_geometry(const queue::Header &,SourceDeadline,std::uint64_t through);
void consume_screen_primitive(const queue::Header &);
void consume_native_ui(const queue::Header &);

bool valid_screen(const screen_source::Draw &);
bool valid_screen_run(const screen_source::TriangleRun &);
void draw_screen(const screen_source::Draw &, bool raster = true);
void draw_screen_vertices(const screen_source::Draw &, std::span<const screen_source::Vertex>);
Delivery consume_screen_run(const screen_source::TriangleRun &, std::size_t &, SourceDeadline, bool);
scene_source::WorldMaterial screen_material(const screen_source::Primitive &,const std::shared_ptr<const void> &);
void apply_screen_material(const screen_source::Draw &);
void apply_world_globals(const scene_source::WorldMaterialGlobals &);
void apply_world_material(const scene_source::WorldMaterial &);
void load_world_palette(const scene_source::PaletteSource &);
void bind_field_placement_texture(const scene_source::WorldDraw &, bool);
void bind_world(const scene_source::WorldDraw &,bool raster);
void draw_world(scene_source::WorldDraw &&, bool raster = true, const scene_source::Camera *camera = nullptr,
                std::optional<std::uint64_t> frame = {}, std::shared_ptr<const scene_source::VisualWorldState> visual = {});

void draw_retained_world(const at1_geometry::WorldBatchLease &,std::size_t row,
                         const scene_source::Camera &,std::uint64_t frame,
                         std::shared_ptr<const scene_source::VisualWorldState>);

bool valid_native_display(const ::at1::display_resources::Turn &);
bool submit_native_display(const ::at1::display_resources::Turn &);
bool submit_native_surface(const ::at1::surface_resources::Turn &);
bool queue_display(const ::at1::display_resources::Turn &);
bool queue_surface(const ::at1::surface_resources::Turn &);
void apply_native_display(const ::at1::display_resources::Turn &);
void apply_native_surface(const ::at1::surface_resources::Turn &);
void retire_image_bindings(std::span<const std::uint64_t>);
::at1::display_resources::RasterBand resolve_backdrop_band(::at1::display_resources::RasterBand);
std::shared_ptr<const ::at1::display_resources::CaptureReceipt> issue_native_capture(const ::at1::display_resources::CaptureSpan &);
gpu::SourceProgress consume_native_capture(const queue::Header &, SourceDeadline);
gpu::SourceProgress consume_picture(const queue::Header &, bool, const std::function<void(const DisplayPicture &)> &, SourceDeadline,bool superseded);

// Check inside retained rosters as well as between FIFO messages.
// The front ticket retains material inheritance and leases on a partial turn.
template<class Draw>
Delivery draw_members(std::size_t count, std::size_t &next, SourceDeadline deadline, Draw draw) {
    do { draw(next++); } while (next < count && std::chrono::steady_clock::now() < deadline);
    return next == count ? Delivery::delivered : Delivery::partial;
}
} // namespace source
} // namespace ps2::renderer
