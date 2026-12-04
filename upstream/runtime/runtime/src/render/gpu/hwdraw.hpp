#pragma once
#include <bitset>
// Native PC scene resources and ordered submission into the GPU command stream.
#include <at1/hal.h>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <functional>
#include <memory>
#include <span>
#include <type_traits>
#include <vector>
#include "at1/motion_presenter.hpp"
#include "at1_hud_source.hpp"
#include "at1_native_capture.hpp"
#include "at1_scene_source.hpp"
#include "native_raster_state.hpp"

namespace at1::native_ui { struct Canvas; }
namespace at1::effect_author { struct Group; }
namespace at1::hd { struct Image; }
#include "at1_dialogue_scene.hpp"
namespace ps2::renderer::gpu::native_ui_bridge { struct Target; }

namespace ps2::renderer::gpu::hw {
namespace native_image { struct Texture; }
struct Context {
    At1HalDevice device;
    At1HalDevice queue;
    At1HalBindGroupLayout layout;
    std::uint32_t scale;
    const char *canvas_shader;
    bool parallel_material_startup = false; // opt in only on the known Vulkan C-ABI path
    void (*drain_pending_submit)() = nullptr; // synchronous callers have no worker to drain
    bool discrete_adapter = false;
    // Borrowed only for synchronous scene_init. The caller supplies the
    // already validated native canvas module.
    At1HalShaderModule startup_canvas_module{};
};
bool try_motion_allocation(const std::function<bool()> &allocate);

inline constexpr unsigned kWorldUniformBytes = 240;
inline constexpr unsigned kScenePortraitLimit = at1::hud_source::capacity / 2;
struct ScenePortrait {
    std::uint32_t primitive; // original shape ordinal, never a compacted index
    at1::hud_source::Vertex source; // copied from the exact admitted XYZ pair
};

// Scene-only sideband. The producer owns the ordered roster, not the atlas,
// and must close it at the end of the same authenticated draw invocation.
struct ScenePartyTicket {
    std::uint64_t invocation{}, frame{}, epoch{};
    at1::ui_coordinates::DisplayMetrics display{};
    bool operator==(const ScenePartyTicket &) const = default;
};
struct ScenePartyPart {
    ScenePartyTicket ticket;
    std::uint32_t ordinal{};
    bool card{}; // distinguish party chrome/ink from the Burst gauge in the union
};
struct ScenePartySprite {
    std::uint32_t primitive;
    ScenePartyPart part;
};
using ScenePartyParam = std::array<std::uint32_t, 64>; // matches the existing 256-byte uniform stride

// Source-owned surface identity, artistic channel/depth formats and logical
// extent. Native allocation and sampling never reconstruct addresses from it.
struct SceneSurfaceBinding {
    std::uint64_t color{},depth{};
    std::uint32_t color_format{},depth_format{};
    std::uint32_t width{},height{};
    bool display_chart=true;
    bool operator==(const SceneSurfaceBinding &) const = default;
};
// The immutable image owns the texels. The draw owns the source rectangle
// and sampling policy, and the renderer binds the resident sampled image.
struct SceneReplacement {
    using Buffer = std::shared_ptr<std::remove_pointer_t<At1HalBuffer>>;
    std::shared_ptr<const ::at1::hd::Image> image;
    // Width, height, source origin and extent, and format/sampling.
    std::array<std::uint32_t,7> descriptor{};
    bool operator==(const SceneReplacement &) const = default;
    explicit operator bool() const { return bool(image); }
};


struct SceneMaterial {
    SceneRasterState raster;
    std::uint32_t mip_policy{}; // single TEX1 policy word read by the native shader
    std::shared_ptr<const native_image::Texture> image;
    std::uint64_t surface{};
    SceneReplacement replacement;
    std::uint32_t sample_u{}; // half-open U range, first low and past-last high
    ::at1::display_resources::RasterBand raster_band;
};

struct SceneBatch {
    const std::uint32_t *prims;    // 28 words per shape (gpu.cpp's record)
    std::uint32_t prim_count;
    std::span<const SceneMaterial> materials;
    std::uint32_t width{},height{},color_format{},depth_format{};
    bool zte, zwrite;
    int minx, miny, maxx, maxy;
    std::uint64_t frame;
    std::span<const ScenePortrait> portraits{};
    bool portrait_ordinals_valid = true; // false after shape rewrite or sideband overflow
    bool wide_only = false; // source viewport culled the draw; native projection owns the visible sideband
    std::span<const ScenePartySprite> party{};
    bool party_ordinals_valid = true;
    bool audit_wide = false; // actual ingress frame is in the existing scene-audit window
    std::uint32_t actor_tip_ordinal=~0u;
    std::uint64_t actor_tip_source{}, actor_tip_serial{};
    std::uint32_t actor_tip_slot{};
    std::span<const ScenePortrait> pointer_parts{}; // passive source group, no draw suppression
    bool pointer_ordinals_valid=true;
    std::uint64_t input_source{}; // ordered source token, independent of EE progress
    std::uint64_t color_resource{},depth_resource{};
    bool initialize_surfaces{};
    bool trace_display_bank{};
};
inline constexpr std::uint32_t kSceneStaticTexture = 0x800u; // whole stock texture has no rendered subpixels
inline constexpr std::uint32_t kSceneStaticSprite = 0x1000u; // authored unit sprite samples are certified host uploads
inline constexpr std::uint32_t kSceneRenderedTexture = 0x2000u; // native sampler provenance at one sample per source pixel
struct SceneDisplay {
    std::uint64_t color_resource{};
    std::uint32_t width{},height{};
    std::uint64_t source_frame{};
};
void scene_surface_bindings(const std::array<SceneSurfaceBinding,2> &);
void scene_surface_binding(const SceneSurfaceBinding &);
void scene_surface_owner(std::uint64_t,std::weak_ptr<const void>);
std::vector<SceneSurfaceBinding> scene_surface_bindings();
// Sole raster owner for display and offscreen native resources.
bool scene_init(Context &ctx);
// Retire namespace-owned resources while the native Vulkan loader is alive.
void scene_shutdown(bool descriptor_caches_alive) noexcept;
// Keep source capability separate from the requested centered X projection.
// The standard overload selects the exact 4:3 and 16:9 charts.
void scene_extent(std::uint32_t width, std::uint32_t height, std::uint32_t logical_w, std::uint32_t logical_h,
                  bool widescreen = false);
void scene_extent(std::uint32_t width, std::uint32_t height, std::uint32_t logical_w, std::uint32_t logical_h,
                  bool widescreen, float x_scale);
// Shader parameter ABI: 0 and 1 retain the classic and 16:9 integer paths;
// other values carry the exact positive IEEE-754 projection scale.
constexpr std::uint32_t scene_x_projection(float x_scale) noexcept {
    return x_scale == 1.0f ? 0u : x_scale == 0.75f ? 1u : std::bit_cast<std::uint32_t>(x_scale);
}
// Raw projected geometry may be visible in the native view even when the
// canonical GS scissor rejects it. No GS command or guest state is modified.
bool scene_unclipped_visible(const std::uint32_t *setup, const std::uint32_t *primitive, int portrait_dx = 0,
                             const char **refusal = nullptr);
enum class WideRefusal { visibility, owner, scene };
void scene_audit_wide_refusal(WideRefusal stage, const char *reason, std::uint64_t ingress_frame,
                              std::uint32_t command, const SceneSurfaceBinding &requested);


void scene_batch(const SceneBatch &b, bool mipmapped);
std::array<std::uint32_t,2> scene_target_extent(const SceneBatch &);
std::optional<scene_source::RoomViewport> scene_room_viewport(std::uint64_t color,std::uint64_t depth,
                                                              unsigned width,unsigned height) noexcept;
void scene_display_target(const SceneBatch &);
struct SceneColorRead;
void scene_surface_rgb24(std::uint64_t resource,unsigned width,unsigned height,
                         std::shared_ptr<const ::at1::hd::Image> image,bool surround=false,
                         std::shared_ptr<const SceneColorRead> raster={});

// Direct source-resource submission. Local geometry belongs to the location,
// independently of camera samples and presentation targets. Material words are
// imported once into native material storage; they are never raster commands.
struct SceneWorldDraw {
    scene_source::WorldDraw object;
    std::array<std::uint32_t,40> setup{};
    std::array<std::uint32_t,8> mipmaps{};
    std::array<std::uint32_t,2> xy_offset{};
    SceneReplacement replacement;
    bool static_texture{};
    std::shared_ptr<const native_image::Texture> native_image;
    std::uint64_t color_resource{},depth_resource{};
    std::uint32_t width{},height{};
};
// Requires a source accepted by scene_source::valid, as supplied by
// gpu::draw_world_geometry; the render-owner adapter does not mutate it.
void scene_world_draw(const SceneWorldDraw &);
void scene_world_prepare(const scene_source::WorldMeshResource &);
void scene_world_prepare_batch(std::span<const scene_source::WorldMeshResource>);
void scene_world_uv_prepare(std::shared_ptr<scene_source::WorldUvValue>);
bool scene_world_uv_resolve(std::span<const std::shared_ptr<scene_source::WorldUvValue>>,
                           std::span<std::array<std::uint32_t,2>>);
// Release the owner's meshes/materials at the actual location/resource unload.
// In-flight source and sampled frames retain their immutable GPU allocations.
void scene_world_retire_range(std::uint32_t begin,std::uint32_t bytes);

// Output clip in physical samples and the logical viewport that maps to them.
struct SceneCanvas {
    std::uint32_t x = 0, y = 0, width = 0, height = 0, logical_w = 0, logical_h = 0;
    bool widescreen = false;
    std::uint32_t source_x = 0, source_y = 0;
    float x_scale = 1.0f;
};
SceneCanvas scene_canvas(const native_ui_bridge::Target &target, const at1::native_ui::Canvas &canvas,
                         std::uint32_t param_offset, At1HalBuffer ink_atlas=nullptr);
SceneCanvas scene_canvas(const native_ui_bridge::Target &target, const at1::native_ui::Canvas &canvas,
                         std::uint32_t param_offset, const ScenePartyPart *party, At1HalBuffer ink_atlas=nullptr);
void scene_party_finish(const ScenePartyTicket &ticket, unsigned count);
void scene_party_finish_source(std::uint64_t frame, bool wide);
// Begin/end follow the complete authenticated AOT draw. Canonical commands
// and attachment contents stay valid if collection cannot be moved as a unit.
bool scene_dialogue_begin(const at1::dialogue_scene::Ticket &ticket);
at1::dialogue_scene::Receipt scene_dialogue_end(const at1::dialogue_scene::Ticket &ticket,
    std::span<ScenePartyParam> params, bool empty_body);
void scene_dialogue_cancel();
void scene_dialogue_retire();
at1::dialogue_scene::Receipt scene_dialogue_selected();

struct ScenePicture {
    std::uint32_t width = 0, height = 0, triangles = 0, rgba8_draws = 0, sprites = 0, canvases = 0;
    const char *reason = "no eligible scene content";
    std::uint32_t detail[6]{};
    std::uint64_t audit_bank = 0; // render attachment generation, not source frame
};
// Select the source-owned color resource and its exact logical viewport.
ScenePicture scene_picture(const SceneDisplay &d, bool non_movie_source = false, bool audit = false);
// Immutable color of the exact selected picture. The lease keeps its view
// alive through delayed presents; later writers detach before changing it.
struct SceneTexture {
    At1HalTextureView view{};
    std::shared_ptr<const void> owner;
    std::uint64_t generation{};
    std::uint32_t width{}, height{};
    At1HalTexture color{}; // same pinned image, for explicit ordered capture
    // Exact source token with a possible typed draw in this seal. Zero proves
    // no candidate; nonzero is not coverage or permission to interpolate.
    std::uint64_t motion_candidate{};
    std::uint64_t encounter_field{}; // authored field-camera generation on the sealed color
    at1::dialogue_scene::Receipt dialogue;
    desktop_input::GeometryReceipt geometry;
    explicit operator bool() const { return view && owner && generation; }
};
// A refused destination must not publish a seal or consume one-shot layers.
using SceneTextureDestination = bool (*)(At1HalTextureView, void *);
SceneTexture scene_seal_texture(SceneTextureDestination destination = nullptr, void *context = nullptr);
// Read-only resource value at the caller's ordered position. It does not
// select scanout, resume a target, record presentation or grant write access.
struct SceneColorRead {
    At1HalTexture color{};
    At1HalTextureView view{};
    std::shared_ptr<const void> owner;
    std::uint64_t resource{},generation{};
    std::uint32_t width{},height{},logical_w{},logical_h{},scale{};
    float x_scale{1};
    explicit operator bool() const { return color && view && owner && resource && generation; }
};
SceneColorRead scene_read_color(std::uint64_t resource);
struct SceneSurfaceRead {
    SceneColorRead color;
    At1HalTexture integer{},depth{};
    std::shared_ptr<const void> depth_owner;
    std::uint64_t depth_resource{};
    bool exact_float{},widescreen{};
    explicit operator bool() const { return color && integer && depth && depth_owner && depth_resource; }
};
SceneSurfaceRead scene_read_surface(std::uint64_t resource);
// Explicit checkpoint/raw-depth consumer. Encode after pending scene work
// and before scene_read_surface; submit through the normal queue owner.
void scene_export_depth(At1HalEncoder,std::uint64_t resource);
struct SceneSurfaceValue {
    std::uint64_t color_resource{},depth_resource{};
    std::uint32_t width{},height{},logical_w{},logical_h{},scale{},exact_float{},widescreen{};
    float x_scale{1};
    std::vector<std::uint32_t> color,integer,depth;
};
void scene_restore_surface_values(std::vector<SceneSurfaceValue>);
// Re-establish the published resources at a state/extent boundary, before
// another writer or reader can address them. Never called by capture.
void scene_restore_surfaces();
void scene_reset(bool source_replaced = false);

void scene_position(std::uint32_t commands);
// Hardware scene attachments at the current source position, not scanout.
// Only the render owner can observe and append to this generation.
struct SceneAttachment {
    At1HalTextureView color{}, depth{};
    std::uint64_t generation{};
    std::uint32_t width{}, height{}, logical_w{}, logical_h{};
    float x_scale{1};
};
SceneAttachment scene_attachment();
// Read-only field owner of the named native color surface. Never detaches a color
// lease, resumes a bank, reorders operations, or grants permission to draw.
std::uint64_t scene_encounter_field(std::uint64_t color_resource);
// A live attachment with the exact canonical color owner, not merely an
// attachment of the expected size. This does not authorize any write.
SceneAttachment scene_attachment_for_color(std::uint64_t color_resource);
bool authored_scene_init(At1HalDevice device,At1HalDevice queue);
void authored_scene_device_reset();
bool append_authored_scene(const SceneAttachment &target,const ::at1::effect_author::Group &group);
::at1::wgpu_scene::EffectRenderer &scene_motion_renderer() noexcept;
struct SceneMotionFrame {
    std::uint64_t picture{}, layout{}, continuity{};
    ::at1::wgpu_scene::HeldSceneTarget::Lease target;
    ::at1::effect_author::Group group;
    std::vector<::at1::wgpu_scene::AuthoredPart> parts;
    ::at1::wgpu_scene::MotionScene::Lease scene;
    std::uint64_t held_world_source{}; // last tick in the contiguous confirmed hold of the previous world's color
};
// Render owner only. Capture never changes canonical draw admission, and
// defaults to off. A seal is consumable once, after its command is recorded.
void scene_motion_capture(bool enabled) noexcept;
bool scene_motion_capturing() noexcept;
void scene_motion_audit(std::uint64_t picture) noexcept;
[[nodiscard]] std::optional<SceneMotionFrame> take_scene_motion(std::uint64_t picture,std::uint64_t layout) noexcept;
// This is the encoder callback width, not the per-submit admission limit.
// The consumer hands over only a contiguous run with the same callback,
// target generation and canonical command position. The callback owns pass
// grouping; it must close any render pass before returning.
inline constexpr std::size_t kSceneAuthoredLimit = 32;
enum class SceneDepthAccess { read_only, may_write };
using RecordSceneWork = void (*)(At1HalEncoder, std::span<const void *const>) noexcept;
// Optional authored work must not force a flush just to find a free slot.
// This is a render-owner preflight only; scene_append still authorizes the target.
bool scene_authored_room();
bool scene_append(std::uint64_t generation, std::shared_ptr<const void> owned, RecordSceneWork record,
                  SceneDepthAccess depth=SceneDepthAccess::may_write,
                  const ::at1::effect_author::Group *recipe=nullptr,
                  std::shared_ptr<const ::at1::wgpu_scene::EffectRenderer::Recording> resident={});
bool scene_pending();
std::size_t pending_world_draws();
bool scene_before(std::uint32_t command);
// Borrow mutable native party parameters only during synchronous preparation.
void scene_prepare(std::span<ScenePartyParam> params={});

// Encode scene work before the specified canonical command; return the open
// compute pass, if any, so submission keeps both operations in source order.
At1HalComputePass scene_encode(At1HalEncoder enc, std::uint32_t upto,
                                    At1HalComputePass pass, At1HalBindGroup scene_data);
void scene_submitted();

extern bool g_memlog;
void memlog_report(At1HalDevice device, At1HalSubmissionIndex submitted, std::uint64_t frame);
inline void memlog_tick(At1HalDevice device, At1HalSubmissionIndex submitted, std::uint64_t frame) {
    if (g_memlog) memlog_report(device, submitted, frame);
}
}
