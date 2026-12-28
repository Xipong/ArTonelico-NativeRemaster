#pragma once

#include "state.hpp"

namespace ps2::renderer::gpu::hw {
namespace live {

LOp &push_op(LOp::Kind kind, Gen *g);
void append_world(Gen &target,std::uint64_t layout,std::shared_ptr<WorldInstance> instance);

void reset_physical_prefix() noexcept;

// Advance the actual shared physical Z plane. A later draw or seal cannot
// inherit proof for a different color target whose depth was overwritten.
bool motion_write(const LOp &op,bool depth) noexcept;

inline std::shared_ptr<OwnedScene> acquire_composition() {
    for (const auto &slot:LV.visual_compositions)
        if (slot.use_count()==1)return slot;
    return LV.visual_compositions.emplace_back(std::make_shared<OwnedScene>());
}

void motion_begin_native(Gen &g,const LOp &draw);

// A scalar depth seed may initialize either representation independently.
bool clear_depth_planes(At1VkEncoder,At1VkTexture raw,At1VkTexture floating,std::uint32_t value,
                        scene_snapshot_batch::Rect area={},At1VkStringView label=AT1_VK_STRING_VIEW_INIT);

// A snapshot is one dependency on the attachment tuple. Optional planes
// are selected by the seed's storage contract, never by the driver.
struct SeedCopyPlane { At1VkTexture from{},to{}; };
void copy_seed_attachments(At1VkEncoder encoder,At1VkExtent3D extent,
        std::array<SeedCopyPlane,3> planes,At1VkOrigin3D source={},At1VkOrigin3D destination={});

// The scene owner has proved this rectangular read at the current draw.
// Both independent planes can acquire transfer access at the same boundary.
void copy_snapshot_box(At1VkEncoder encoder,scene_snapshot_batch::Rect box,
                       At1VkTexture first,At1VkTexture first_snapshot,
                       At1VkTexture second=nullptr,At1VkTexture second_snapshot=nullptr);

enum class SeedRole { attachment_tuple, color_continuation };

bool motion_snapshot_seed(At1VkEncoder enc,Gen &g,SeedRole role=SeedRole::attachment_tuple);

inline void ensure_motion(At1VkEncoder encoder,const LOp &op,SeedRole role=SeedRole::attachment_tuple) {
    auto &g=*op.g;
    if (g.motion) return;
    motion_begin_native(g,op);
    motion_snapshot_seed(encoder,g,role);
}

// This is an optimization of a source-owned prefix, not a fall back to
// blending endpoints. Only a complete native overwrite can authorize a
// plane, and a written mover permanently consumes that authorization until
// the particular plane is overwritten again. Z authority follows shared Z.
void motion_mark_written(const LOp &op) noexcept;

inline void motion_prefix_before_draw(At1VkEncoder enc,const LOp &op) {
    auto &g=*op.g;
    if (!op.picture_layout || op.motion_epoch!=LV.motion_epoch || !g.depth_owner ||
        op.clear_color || op.clear_depth || op.motion_seed || op.motion_clear ||
        owns_motion_prefix(op)) return;
    // Never seed over an unsupported suffix or an already-drawn mover.
    const ResourcePrefixStamp prefix{op.motion_epoch,op.picture_layout};
    if (g.motion_clean_color!=prefix || g.depth_owner->motion_clean_z!=prefix ||
        !g.color || !g.depth || !g.depth_owner->integer || g.depth_owner->motion_revision==UINT64_MAX) return;
    motion_begin_native(g,op);
    if (!motion_snapshot_seed(enc,g)) throw std::runtime_error("Cannot retain native feedback resource prefix");
}

void publish_visual_scene(const LOp &op);

void record_motion_authored(const LOp &op,const SceneWork::Effect &work,const ::at1::effect_author::Group &group);

std::unique_ptr<Gen> make_gen(int w, int h, std::uint32_t logical_w = 0, std::uint32_t logical_h = 0,
                              bool depth = true,std::uint64_t trace_source=0,
                              SceneColorStorage retained_color={});

// A leased present owns color. Recorded operations retain the old Gen and
// its exact views, while the new generation shares the working depth plane.
Gen *writable_scene(Gen *old, SceneForkReason reason,std::uint64_t trace_source=0);

inline void release_idle_source_snapshots() {
    for (auto &slot:LV.free_sources) slot.storage.reset();
}

// Called only after the entire source tape has been handed off. Vulkan retains
// encoded views, and the next source is ordered behind that handoff. No
// published color, decoded texture or motion recipe owns the scratch pixels.
void recycle_source_snapshot(Gen *g);

// The source recorder queues each copy before its readers and drains the
// previous handoff before recording the next. Published colors and frozen
// source snapshots have separate storage.
const SceneShadow *scene_shadow(const Gen &g,bool acquire=true,const char **failure=nullptr);

void make_source_snapshot(Gen &g);

SceneWork::ReplayFeedback &replay_feedback(bool physical,unsigned width,unsigned height);

// Transient feedback may be shared in queue order. Exact depth belongs to
// the same output lease as its color/D32 and survives neighboring recordings.
void prepare_replay_resources(std::uint32_t width,std::uint32_t height);
Gen *visual_target_planes(const ::at1::vulkan_scene::VisualTarget &) noexcept;
Gen &ensure_visual_target_planes(const ::at1::vulkan_scene::VisualTarget &);
Gen &private_source_planes(At1VkEncoder,const Gen &);
Gen &private_source_color(At1VkEncoder,const OwnedScene &);

bool decodable_of(const std::uint32_t *s);

inline bool pipelines_ok(const Look &l) {
    return pipeline_for(l, false) && (!l.two_pass || pipeline_for(l, true));
}

void scene_refuse();

constexpr bool scene_indexed_psm(std::uint32_t psm) noexcept {
    switch (psm) {
    case 0x13: case 0x14: case 0x1B: case 0x24: case 0x2C: return true;
    default: return false;
    }
}

// Formats with per-texel alpha after ordinary palette or TEXA expansion.
// Rendered surfaces, replacement art and effects have separate owners.
constexpr bool scene_alpha_image_psm(std::uint32_t psm) noexcept {
    return psm==PSMCT32 || psm==PSMCT16 || psm==PSMCT16S || scene_indexed_psm(psm);
}

inline bool scene_indexed_point_sprite(const std::uint32_t *s, const ScenePrimitive &r, bool rgba8) {
    constexpr unsigned texture = 2, fixed_uv = 16, bilinear = 16384;
    return !rgba8 && r.kind()==ScenePrimitive::Kind::rectangle && (s[0]&(texture|fixed_uv|bilinear))==(texture|fixed_uv) && scene_indexed_psm(s[14]);
}

void scene_discrete_shape_vertices(const ScenePrimitive &r, std::uint32_t si, bool raw_depth=false);

void scene_shape_vertices(const ScenePrimitive &r, std::uint32_t si, bool raw_depth=false);

bool scene_replacement_payload(const SceneReplacement &replacement);

inline constexpr unsigned kSurfaceOnlySource=2097152u;

// Pixel ownership is independent of the historical direct-color marker.
// The decoder resolves both CLUT and TEXA before generating RGBA mips.
inline bool whole_image_filter(const std::uint32_t *s,const native_image::Texture &image) {
    constexpr unsigned linear=2u|16384u,actor_filter=1u<<17;
    if((s[0]&(linear|actor_filter))!=linear || (s[0]&(8u|1024u))==(8u|1024u) ||
       s[raster_word::source_flags] || s[raster_word::mip_policy] || (s[7]&0x0a000000u))return false;
    if(!(s[14]<=2 || s[14]==PSMCT16S || scene_indexed_psm(s[14])))return false;
    const auto tw=s[15]&255u,th=s[15]>>8;
    return image.levels==1 && tw<=11 && th<=11 && (tw || th) &&
        image.width==(1u<<tw) && image.height==(1u<<th);
}

bool scene_material_af(const std::uint32_t *s, const ScenePrimitive &r,
                       std::span<const std::uint32_t> replacement);

// The source selects how to interpret the six texture chart words.
// Native level-zero triangles have neither a framebuffer nor a sprite chart.
// Compile WMS/WMT once alongside the resident setup shared by all its poses.
void stock_triangle_address(std::array<std::uint32_t,kHwSetup> &words);

inline constexpr unsigned surface_sampling_charts=4194304u|4096u|8u|16u;
inline bool screen_uses_decoded_level_zero(const std::uint32_t *words,bool replacement,bool anisotropic) {
    // Point/linear addressing, atlas bounds, modulation, fog and exact alpha
    // filtering are shared by both programs. Only their texture owners differ.
    return !(words[0]&2u) || (!replacement && !anisotropic && !words[raster_word::mip_policy] &&
        !(words[raster_word::source_flags]&surface_sampling_charts));
}

// Native projection is applied only to owned PC vertices. Original GS
// coordinates, packet bytes, raster scissors and framebuffer pitch stay intact.
inline float scene_project_x(float x, std::uint32_t logical_w = SC.chart().logical_w, float x_scale = SC.chart().x_scale) {
    if (x_scale == ::at1::camera::classic_x_scale) return x;
    if (x_scale == ::at1::camera::wide_x_scale) return at1_scene_visibility::project_x(x,float(logical_w));
    return float(::at1::camera::project_x(x,logical_w,x_scale));
}
inline std::uint32_t scene_x_edge(float edge) {
    return projected_sample_start(scene_project_x(edge), SC.chart().width, SC.chart().logical_w);
}
// A whole source viewport is the native world viewport. A smaller explicit
// scissor remains a source-space UI/scene clip and follows the same projection.
inline bool scene_full_x_scissor(std::uint32_t word, std::uint32_t logical_w = SC.chart().logical_w) {
    return !(word & 65535u) && (word >> 16) >= logical_w - 1;
}

// Feedback is a copy of the already rendered picture, not new continuous
// artwork. The source sprite covers ceil(X0)..ceil(X1)-1 GS cells even when
// its last vertex stops a fraction before the next cell. Keeping that inset
// as a physical raster edge leaves a line between successive copy strips.
// Only change destination coverage: the feedback shader still reads the
// original native sample (and the admitted translation/filter phase).
bool scene_feedback_target_edges(std::size_t begin, const ScenePrimitive &r, bool viewport_space);

// First PC sample whose center is on or after a logical scissor edge.
inline std::uint32_t scene_edge(std::uint32_t edge, std::uint32_t size, std::uint32_t logical) {
    return static_cast<std::uint32_t>((2ull * edge * size + logical - 1) / (2ull * logical));
}

// A discrete GS cell owns a known set of PC sample centers. Put its raster
// edges on integer PC boundaries, not vendor subpixel bins near those centers.
// This is only for discrete cells, never continuous sprites/triangles.
void scene_discrete_target_edges(std::size_t begin, unsigned width, unsigned height,
                                 unsigned logical_w, unsigned logical_h);

} // namespace live

// Finite shader/attachment signatures, derived from the renderer's semantic
// states. Material numbers, fades, gates and texture replacements are values.
void prepare_scene_pipelines();
void prepare_native_scene_pipelines();

bool init_scene(Context &ctx);

void prepare_map_inputs(Context &ctx,FixedRasterInputs &inputs);

void map_materials(const FixedRasterInputs &inputs, PipelineUse use);

void prepare_sprite_inputs(Context &ctx,FixedRasterInputs &inputs);

void sprite_materials(const FixedRasterInputs &inputs, PipelineUse use);

namespace live {

// The source tape may resume a retained color writer only before encoding.
inline bool can_resume() { return !SC.selection && !LV.prepared && !LV.cursor; }

inline bool compatible_scale(const Gen &g) {
    return g.admitted_layout!=authored_scene::layout.load(std::memory_order_relaxed) ||
        g.chart_pending || g.scale==LV.ctx.scale;
}

const HeldCanvasInk *retain_scene_canvas(const LOp &op,const SceneCanvasData &data,bool &reuse);

} // namespace live

// Tests that reject every fragment, or mask both attachments, do not
// require a texture; their original place in source order is unchanged.
struct SceneWrites {
    bool color{},depth{},needs_depth{},valid=true;
    bool any() const noexcept { return color||depth; }
};
SceneWrites scene_attachment_writes(const std::uint32_t *s) noexcept;

namespace live {

inline static bool matches_chart(const Gen &g,const SceneOutput &chart) {
    return g.w==int(chart.width) && g.h==int(chart.height) && g.scale==LV.ctx.scale &&
        g.x_scale==chart.x_scale && g.widescreen==chart.widescreen;
}

void admit_saved_color(std::uint64_t resource);

Gen *demand_chart(Gen &old);
}

void scene_bind_target(const SceneBatch &b,live::LOp **color_init=nullptr);

namespace internal {
// These Upload allocations are immutable after publication. Queue order cannot change a
// retained frame's geometry, even when the same resource ID is revised later.
template<class T>
live::SceneBuffer resident_buffer(std::span<const T> bytes,At1VkBufferUsage usage,const char *label="world material") {
    auto desc=AT1_VK_BUFFER_DESCRIPTOR_INIT;
    desc.label=sv(label);
    desc.size=std::max<std::size_t>(16,bytes.size_bytes());
    desc.usage=usage; desc.memory=At1VkMemory_Upload;
    auto buffer=live::SceneBuffer(at1VkDeviceCreateBuffer(live::LV.ctx.device,&desc),at1VkBufferRelease);
    if (!buffer) throw std::runtime_error("Cannot allocate resident world resource");
    auto *mapped=at1VkBufferHostPointer(buffer.get());
    if (!mapped) throw std::runtime_error("Cannot initialize resident world resource");
    std::memset(mapped,0,desc.size);
    std::memcpy(mapped,bytes.data(),bytes.size_bytes());
    if(!at1VkBufferFlush(buffer.get(),0,desc.size))throw std::runtime_error("Cannot publish resident world resource");
    return buffer;
}

std::pair<live::SceneBuffer,std::uint32_t> resident_world_material(const live::WorldMaterialWords &words);

scene_source::Vector world_matrix_vector(const scene_source::Matrix &matrix,const scene_source::Vector &v);

inline scene_source::Matrix world_matrix_product(const scene_source::Matrix &a,const scene_source::Matrix &b) {
    return {world_matrix_vector(a,b[0]),world_matrix_vector(a,b[1]),world_matrix_vector(a,b[2]),world_matrix_vector(a,b[3])};
}

// Position inputs shared by the HiP visibility proof and the complete
// raster pose. No material, tint, UV, floor or billboard data is read here.
inline void world_position_uniform(live::WorldUniform &state,const SceneWorldDraw &draw,
        const scene_source::WorldPose &pose,const live::Gen &target) {
    using Topology=scene_source::WorldTopology;
    const auto topology=draw.object.geometry->topology;
    state.rect={float(target.logical_w),float(target.logical_h),float(target.h),target.x_scale};
    state.model=pose.model;
    state.xy_kind={float(draw.xy_offset[0]),float(draw.xy_offset[1]),0,
        topology==Topology::rectangle ? 1.f :
        topology==Topology::lines || topology==Topology::line_strip ? 2.f :
        topology==Topology::points ? 3.f : 0.f};
    state.parameters[1]=float(target.w);
}

live::WorldDrawParameters world_uniform(const SceneWorldDraw &draw,const live::SampledWorld &sample,
        const live::Gen &target,const live::WorldMesh &mesh,
        const live::WorldSkinPrefix *prefix=nullptr);

live::WorldParameters upload_world_parameters(const live::WorldUniform &state);

// The source polygon is convex and gains at most one corner per plane.
live::WorldFloorClip &world_floor_clip(const live::WorldMesh &mesh,const live::WorldDrawParameters &state);

// A planar panorama has one sampled rectangle for both sides of the aperture.
// Quantize its four corners once, including the authored cell boundary. A
// nearest texel can change when a projected edge rounds up by 1/16 pixel.
std::optional<live::WorldUniform> project_panorama(const live::WorldDrawParameters &state,
        const scene_source::WorldDraw &draw,const scene_source::Camera &camera,const live::WorldMesh &mesh);

live::WorldUniform pack_world_particle_parameters(const live::WorldDrawParameters &state);

void admit_world_geometry(const live::WorldInstance &node,At1VkEncoder encoder);
live::WorldUniform bind_world_geometry(live::WorldUniform state,const live::WorldInstance &node);
inline live::WorldUniform bind_world_geometry(const live::WorldDrawParameters &state,const live::WorldInstance &node) {
    return bind_world_geometry((unsigned(state.xy_kind[2])&4u) ? pack_world_particle_parameters(state) :
        static_cast<const live::WorldUniform &>(state),node);
}

inline live::WorldParameters upload_world_parameters(const live::WorldDrawParameters &state) {
    if ((unsigned(state.xy_kind[2])&4u)==0u)return upload_world_parameters(static_cast<const live::WorldUniform &>(state));
    return upload_world_parameters(pack_world_particle_parameters(state));
}

// Both encoders hold immutable slices. The bounded render-owner cache also
// reuses small sets of interleaved cameras across successive submissions.
const live::WorldCameraLease *world_camera_parameters(const scene_source::Camera &camera,
        const live::WorldUniform &pose,bool share_charts);

live::WorldModelUniform world_model_uniform(const scene_source::WorldModelSample &source,
        std::optional<std::int64_t> raster_time={},live::SampledModelCamera *camera=nullptr);

live::WorldParameters upload_world_model(const live::WorldModelUniform &state);

// Return a resident immutable source slice only for its exact final value.
// A sampled or UV-bound value remains owned by the consuming encoder.
NativeBufferSlice world_source_program(const live::WorldInstance &node,const live::WorldModelUniform &state);

std::shared_ptr<const live::WorldImage> resident_world_image(const SceneWorldDraw &draw);

std::shared_ptr<const live::WorldMesh> resident_mesh(
        const std::shared_ptr<const scene_source::WorldGeometry> &geometry);
}

void scene_physical_scissor(const std::uint32_t *s,std::uint32_t *sc,bool source_right_edge=false);

namespace internal {
struct DialogueCapture {
    at1::dialogue_scene::Ticket ticket;
    std::uint64_t bank{};
    std::size_t first{}, first_run{}, first_vertex{};
    std::size_t actor_tip_first{};
    unsigned actor_tips{};
};
extern DialogueCapture scene_dialogue;
}

namespace internal {
using SceneCanvasX=at1::ui_coordinates::source::CanvasSpan;
inline std::optional<SceneCanvasX> scene_canvas_x(int x,unsigned source_w,
                                         unsigned physical_w,float x_scale) {
    return at1::ui_coordinates::source::HorizontalPlacement{physical_w,x_scale,0}.canvas(x,source_w);
}
inline void scene_canvas_apply_x(live::LOp &op,ScenePartyParam &p,SceneCanvasX x) {
    p[19]=op.rect[0]=x.left;
    p[21]=op.rect[2]=x.width;
    p[25]=x.logical_x;
}
struct DialogueHorizontalEdit {
    std::size_t op{};
    SceneCanvasX x;
};
}

namespace internal {
live::Gen *surface_generation(std::uint64_t resource,bool consume=true);
std::shared_ptr<const void> color_lease(live::Gen &generation);
}

void queue_visual_read(live::Gen &g,bool depth=false);

namespace live {
void restore_saved_planes(At1VkEncoder encoder,Gen &g,bool color,bool depth);
}

void scene_commit_party(bool prepare,std::span<ScenePartyParam> params={});

// Only explicit native-resource draws consume the source raster buffers.
// A visual publication keeps its own persistent geometry and never uploads
// an unused second copy of every source vertex or material row.
void ensure_source_raster_upload();

} // namespace ps2::renderer::gpu::hw
