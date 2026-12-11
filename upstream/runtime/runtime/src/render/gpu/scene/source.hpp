#pragma once

#include "state.hpp"

namespace ps2::renderer::gpu::hw {
namespace live {

LOp &push_op(LOp::Kind kind, Gen *g);

void reset_physical_prefix() noexcept;

// Advance the actual shared physical Z plane. A later draw or seal cannot
// inherit proof for a different color target whose depth was overwritten.
bool motion_write(const LOp &op,bool depth) noexcept;

void motion_begin(Gen &g,std::uint64_t layout);

inline std::shared_ptr<OwnedScene> acquire_composition() {
    for (const auto &slot:LV.visual_compositions)
        if (slot.use_count()==1)return slot;
    return LV.visual_compositions.emplace_back(std::make_shared<OwnedScene>());
}

void motion_begin_native(Gen &g,const LOp &draw);

void copy_seed_plane(At1VkEncoder enc,At1VkTexture src,At1VkTexture dst,At1VkExtent3D extent,
                     At1VkTextureAspect aspect=At1VkTextureAspect_All,At1VkOrigin3D source={},At1VkOrigin3D destination={});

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

// This is an optimization of a source-owned prefix, not a fall back to
// blending endpoints. Only a complete native overwrite can authorize a
// plane, and a written mover permanently consumes that authorization until
// the particular plane is overwritten again. Z authority follows shared Z.
void motion_mark_written(const LOp &op) noexcept;

template<class BeforeCopy=decltype([] {})>
void motion_prefix_before_draw(At1VkEncoder enc,const LOp &op,bool spare,BeforeCopy before_copy={}) {
    auto &g=*op.g;
    const ResourcePrefixStamp prefix{op.motion_epoch,op.picture_layout};
    const bool clean_color=g.motion_clean_color==prefix;
    const bool clean_z=g.depth_owner && g.depth_owner->motion_clean_z==prefix;
    auto &audit=g.motion_prefix_audit;
    const bool trace=LV.motion_audit && !audit.frontier;
    const auto note=[&](const char *why) { if (trace) audit.frontier=why; };
    if (trace) {
        audit.previous_refusal=g.motion_refusal;
        audit.command=op.after;
        const auto &l=op.surface_layout;
        audit.color_resource=l.color_resource;audit.depth_resource=l.depth_resource;
        audit.color_format=l.color_format;audit.depth_format=l.depth_format;
        audit.flags=unsigned(clean_color)|(unsigned(clean_z)<<1)|(unsigned(g.motion_alpha_from_mover)<<2)|
            (unsigned(bool(g.motion))<<3)|(unsigned(spare)<<4);
    }
    if (op.motion_epoch!=LV.motion_epoch || !g.depth_owner ||
        op.clear || op.clear_color || op.clear_depth || op.motion_seed || op.motion_clear) return note("unowned-or-clear-draw");
    if (owns_motion_prefix(op)) return note("existing-tape");
    // An unsupported suffix must stay a refusal; never hide it or an
    // already-drawn mover in a newly seeded raster prefix.
    if (!clean_color || !clean_z) {
        const char *reason=!clean_color ? "missing-clean-color-prefix" : "missing-clean-depth-prefix";
        if (g.motion_refusal==std::string_view("no-trackable-draw") ||
            g.motion_refusal==std::string_view("no-complete-clear")) g.motion_refusal=reason;
        return note(reason);
    }
    if (!spare || !op.picture_layout || !g.color || !g.depth || !g.depth_owner->integer ||
        g.depth_owner->motion_revision==UINT64_MAX) {
        g.motion_refusal="ordered-prefix-unavailable";
        return note(g.motion_refusal);
    }
    motion_begin_native(g,op);
    before_copy();
    if (!motion_snapshot_seed(enc,g)) throw std::runtime_error("Cannot retain native feedback resource prefix");
    note(g.motion ? "copied-before-first-owner" : g.motion_refusal);
}

bool motion_draw_identity(const auto &draw) noexcept {
    return draw.motion_part && draw.motion_lifetime;
}

void publish_visual_scene(const LOp &op);

void record_motion_authored(const LOp &op,const SceneWork::AuthoredWork &work);

void make_depth(Gen &g,bool working_float=true,std::uint64_t trace_source=0,bool integer=true);

std::unique_ptr<Gen> make_gen(int w, int h, std::uint32_t logical_w = 0, std::uint32_t logical_h = 0,
                              bool depth = true,std::uint64_t trace_source=0,
                              SceneColorStorage retained_color={});

// A leased present owns color. Recorded operations retain the old Gen and
// its exact views, while the new generation shares the working depth plane.
Gen *writable_scene(Gen *old, SceneForkReason reason,std::uint64_t trace_source=0);

bool create_shadow(SceneShadow &shadow,int width,int height);

inline void release_idle_source_snapshots() {
    for (auto &slot:LV.free_sources) slot.storage.reset();
}

// Called only after the entire source tape has been handed off. Vulkan retains
// encoded views, and the next source is ordered behind that handoff. No
// published color, decoded texture or motion recipe owns the scratch pixels.
void recycle_source_snapshot(Gen *g);

void retire_idle_shadows(SceneWork::ShadowExtent drawable);

// The source recorder queues each copy before its readers and drains the
// previous handoff before recording the next. Published colors and frozen
// source snapshots have separate storage. Use the exact extent for dither.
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

void scene_refuse(const char *reason);

constexpr bool scene_indexed_psm(std::uint32_t psm) noexcept {
    switch (psm) {
    case 0x13: case 0x14: case 0x1B: case 0x24: case 0x2C: return true;
    default: return false;
    }
}

inline bool scene_indexed_point_sprite(const std::uint32_t *s, const ScenePrimitive &r, bool rgba8) {
    constexpr unsigned texture = 2, fixed_uv = 16, bilinear = 16384;
    return !rgba8 && r.kind()==ScenePrimitive::Kind::rectangle && (s[0]&(texture|fixed_uv|bilinear))==(texture|fixed_uv) && scene_indexed_psm(s[14]);
}

unsigned scene_static_sprite_scale(const std::uint32_t *s,const ScenePrimitive &r,bool replacement,
                                   std::array<std::uint32_t,2> &bounds);

// Discrete native lines own their step interpolation. Quantize each byte once
// before expanding its logical cell to two native triangles.
bool scene_line_channel(unsigned a, unsigned b, unsigned k, unsigned steps, unsigned &value);

// Points and lines cover discrete logical cells. Their texture coordinates,
// fog and integer depth are carried by those cells into the normal painter.
bool scene_discrete_shape_ok(const std::uint32_t *s, const ScenePrimitive &r);

void scene_discrete_shape_vertices(const ScenePrimitive &r, std::uint32_t si, bool raw_depth=false);

void scene_shape_vertices(const ScenePrimitive &r, std::uint32_t si, bool raw_depth=false);

bool scene_replacement_payload(const SceneReplacement &replacement);

Gen *demand_chart(Gen &bank);
void admit_saved_color(std::uint64_t resource);

// A textured surface material names its current native owner directly.
Gen *scene_native_source(const std::uint32_t *s, bool replacement,std::uint64_t resource=0);

inline constexpr unsigned kSurfaceOnlySource=2097152u;
bool scene_surface_only_source(const std::uint32_t *s,const ScenePrimitive &r,
                               const Gen &source,bool mip_selection,
                               const std::array<std::uint32_t,2> *cells,std::uint32_t *copy_rect);

// Bound a sprite's snapshot to its rasterized geometry and scissor. Keep
// one logical-cell envelope and one physical pixel of slack for GS cell
// coverage (feedback only) and hardware subpixel rounding.
bool scene_sprite_destination(const ScenePrimitive &r, bool full_surface,
                              const std::uint32_t (&sc)[4], std::uint32_t (&dst)[4], float portrait_dx);

bool scene_primitive_destination(const ScenePrimitive &r,bool full_surface,
                                 const std::uint32_t (&sc)[4],std::uint32_t (&dst)[4]);

bool scene_material_af(const std::uint32_t *s, const ScenePrimitive &r,
                       std::span<const std::uint32_t> replacement);

// Texture charts occupy words 42..47 according to the material's source.
// Native level-zero triangles have neither a framebuffer nor a sprite chart.
// Compile WMS/WMT once alongside the resident setup shared by all its poses.
void stock_triangle_address(std::array<std::uint32_t,kHwSetup> &words);

inline constexpr unsigned surface_sampling_charts=4194304u|4096u|8u|16u;
inline bool screen_uses_decoded_level_zero(const std::uint32_t *words,bool replacement,bool anisotropic) {
    // Point/linear addressing, atlas bounds, modulation, fog and exact alpha
    // filtering are shared by both programs. Only their texture owners differ.
    return !(words[0]&2u) || (!replacement && !anisotropic && !words[52] && !(words[41]&surface_sampling_charts));
}

// Native projection is applied only to owned PC vertices. Original GS
// coordinates, packet bytes, raster scissors and framebuffer pitch stay intact.
inline float scene_project_x(float x, std::uint32_t logical_w = SC.chart().logical_w, float x_scale = SC.chart().x_scale) {
    if (x_scale == ::at1::camera::classic_x_scale) return x;
    if (x_scale == ::at1::camera::wide_x_scale) return at1_scene_visibility::project_x(x,float(logical_w));
    return float(::at1::camera::project_x(x,logical_w,x_scale));
}
inline std::uint32_t scene_projected_edge(float edge, std::uint32_t size, std::uint32_t logical) {
    const double sample = std::ceil(double(edge)*size/logical - 0.5);
    return static_cast<std::uint32_t>(std::clamp(sample, 0.0, double(size)));
}
inline std::uint32_t scene_x_edge(float edge) {
    return scene_projected_edge(scene_project_x(edge), SC.chart().width, SC.chart().logical_w);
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
bool scene_feedback_target_edges(std::size_t begin, const ScenePrimitive &r, bool full_surface);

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

void make_scene_canvas_pipeline(Context &ctx);

// Finite shader/attachment signatures, derived from the renderer's semantic
// states. Material numbers, fades, gates and texture replacements are values.
void prepare_scene_pipelines();
void prepare_native_scene_pipelines();

bool init_scene(Context &ctx);

void prepare_map_inputs(Context &ctx,FixedRasterInputs &inputs);

void map_materials(const FixedRasterInputs &inputs, PipelineUse use);

void prepare_sprite_inputs(Context &ctx,FixedRasterInputs &inputs);

void sprite_materials(const FixedRasterInputs &inputs, PipelineUse use);

bool scene_init(Context &ctx);

void scene_reset_work();

namespace live { void reset_scene_binding_caches(); }

void scene_reset(bool source_replaced);

void scene_release_writer();

// Reactivate the actual still-owned color bank at the writer's ordered
// frontier. No screen copy, temporal hold or extra draw. Depth-dependent
// work may resume only with a current exact depth lease. Old seal commands
// retain their Gen; writable_scene will fork RGB if a present leases it.
live::SceneTarget *scene_retained_target(std::uint64_t resource,std::uint64_t depth_resource,
                                                   bool needs_depth);
bool scene_resume_retained(live::SceneTarget *target);

void scene_extent(std::uint32_t width, std::uint32_t height, std::uint32_t logical_w, std::uint32_t logical_h,
                  bool widescreen, float x_scale);

void scene_extent(std::uint32_t width, std::uint32_t height, std::uint32_t logical_w, std::uint32_t logical_h,
                  bool widescreen);

void scene_audit_wide_refusal(WideRefusal stage, const char *reason, std::uint64_t ingress_frame,
                              std::uint32_t command, const SceneSurfaceBinding &requested);

bool scene_unclipped_visible(const std::uint32_t *s, const ScenePrimitive &r, int portrait_dx,
                             const char **refusal);

namespace live {
LOp *scene_canvas_op(Gen &original,std::uint32_t x0,std::uint32_t y0,std::uint32_t width,
                      std::uint32_t height);

// Source recording and its later samples share these short-lived texture
// leases. A recycled tile's preceding encoders have all been handed off to
// the same queue before the new capture can overwrite its contents.
std::shared_ptr<HeldCanvasInk> canvas_ink(unsigned width,unsigned height,std::uint64_t epoch,const OutlineCapture *outline,bool &reuse);

const HeldCanvasInk *retain_scene_canvas(const LOp &op,const SceneCanvasData &data,bool &reuse);

} // namespace live

SceneCanvas scene_canvas(const at1::native_ui::CanvasTarget &target, const at1::native_ui::Canvas &canvas,
                         std::uint32_t param_offset);

SceneCanvas scene_canvas(const at1::native_ui::CanvasTarget &target, const at1::native_ui::Canvas &canvas,
                         std::uint32_t param_offset, const ScenePartyPart *party);

// Tests that reject every fragment, or mask both attachments, do not
// require a texture; their original place in source order is unchanged.
struct SceneWrites {
    bool color{},depth{},needs_depth{},valid=true;
    bool any() const noexcept { return color||depth; }
};
SceneWrites scene_attachment_writes(const std::uint32_t *s) noexcept;
bool scene_no_attachment_write(const std::uint32_t *s) noexcept;

// Classify the actual source roster, not the broad physical address range
// of a target that might be masked. Special typed owners use their separate
// proof and are not elided by this ordinary-raster rule.
SceneWrites scene_batch_writes(const SceneBatch &b) noexcept;

bool scene_full_opaque_rect(const live::Gen &g, const ScenePrimitive &r,
                                   const std::uint32_t *s, unsigned color_format);

bool scene_full_ct32_backdrop(const live::Gen &g,const ScenePrimitive &r,const std::uint32_t *s);

bool scene_color_fork_compatible(const live::Gen *g,std::uint32_t logical_w,
                                       std::uint32_t logical_h,bool wide,float x_scale,
                                       std::uint32_t width,std::uint32_t height,std::uint64_t resource);

std::array<std::uint32_t,2> scene_target_extent(const SceneBatch &b);

std::optional<scene_source::RoomViewport> scene_room_viewport(std::uint64_t color,std::uint64_t depth,
                                                              unsigned width,unsigned height) noexcept;

void scene_surface_bindings(const std::array<SceneSurfaceBinding,2> &bindings);
void scene_surface_binding(const SceneSurfaceBinding &binding);
void scene_surface_owner(std::uint64_t resource,std::weak_ptr<const void> owner);
void scene_display_bindings(const ::at1::display_resources::Lease &owner,
                            const std::array<SceneSurfaceBinding,2> &bindings);
std::vector<SceneSurfaceBinding> scene_surface_bindings();

std::pair<std::uint64_t,std::uint64_t> scene_surface_identity(const SceneBatch &b);

namespace live {
SceneOutput target_chart(const SceneSurfaceBinding &binding,unsigned color_format);

inline static bool matches_chart(const Gen &g,const SceneOutput &chart) {
    return g.w==int(chart.width) && g.h==int(chart.height) && g.scale==LV.ctx.scale &&
        g.x_scale==chart.x_scale && g.widescreen==chart.widescreen;
}

Gen *depth_producer(std::uint64_t resource,const SceneOutput &chart);

// A checkpoint has one saved value per color and per shared Z. Only a real
// consumer creates storage. A new color can acquire its saved Z even when
// none of the colors serialized alongside it have been requested.
Gen *saved_depth_source(std::uint64_t resource);

void admit_saved_color(std::uint64_t resource);

void publish_chart_depth(const Gen &owner);

Gen *demand_chart(Gen &old);
}

void scene_bind_target(const SceneBatch &b,live::LOp **color_init=nullptr);

void scene_display_target(const SceneBatch &target);

void scene_clear_offscreen_rgba5551(const SceneBatch &target,std::uint32_t rgba);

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

void scene_world_uv_prepare(std::shared_ptr<scene_source::WorldUvValue> value);

void scene_world_retire_range(std::uint32_t begin,std::uint32_t bytes,scene_source::VisualTime retired);

void scene_physical_scissor(const std::uint32_t *s,std::uint32_t *sc);

void scene_world_draw(SceneWorldDraw draw);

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
void scene_batch(const SceneBatch &b, bool mipmapped);

ScenePicture scene_picture(const SceneDisplay &d, bool non_movie_source, bool audit);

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
bool scene_dialogue_begin(const at1::dialogue_scene::Ticket &ticket);
void scene_dialogue_cancel();
void scene_dialogue_retire();
at1::dialogue_scene::Receipt scene_dialogue_selected();

at1::dialogue_scene::Receipt scene_dialogue_end(const at1::dialogue_scene::Ticket &ticket,
        std::span<ScenePartyParam> params, bool empty_body);

void scene_party_finish(const ScenePartyTicket &ticket, unsigned count);

void scene_finish_hud(const at1::hud_source::FrameRoster &hud,bool wide);

void scene_seal_selection();

namespace internal {
live::Gen *surface_generation(std::uint64_t resource,bool consume=true);
std::shared_ptr<const void> color_lease(live::Gen &generation);
}

void scene_surface_rgb24(std::uint64_t resource,unsigned width,unsigned height,
                         std::shared_ptr<const std::vector<std::uint32_t>> pixels,bool surround,
                         ::at1::display_resources::RasterLease raster,::at1::display_resources::RasterGrid grid);

void queue_visual_read(live::Gen &g,bool depth=false);

SceneColorRead ordered_color_read(live::Gen &bank,bool depth);

SceneColorRead scene_read_color(std::uint64_t resource);

SceneSurfaceRead scene_read_surface(std::uint64_t resource);

SceneCheckpointPlanes scene_checkpoint_planes(const SceneSurfaceRead &surface);

void scene_publish_checkpoint_planes(const SceneSurfaceRead &surface,const SceneCheckpointPlanes &value);

namespace live {
void restore_saved_planes(At1VkEncoder encoder,Gen &g,bool color,bool depth);
}
void scene_export_depth(At1VkEncoder encoder,std::uint64_t resource);

SceneSavedSurface scene_saved_surface(std::uint64_t resource);

// Older checkpoints and direct imports may describe independently supplied
// planes. Grant the exact-grid proof only for the samples being restored.
bool checkpoint_has_exact_float(const SceneSurfaceValue &value);

void scene_restore_surface_values(std::vector<SceneSurfaceValue> values);

SceneTexture scene_seal_texture(SceneTextureDestination destination, void *context);

std::uint64_t scene_encounter_field(std::uint64_t resource);

void scene_position(std::uint32_t commands);

SceneAttachment scene_attachment(std::uint32_t logical_w,std::uint32_t logical_h,std::uint64_t color,std::uint64_t depth);

SceneAttachment scene_attachment_for_color(std::uint64_t resource);

void scene_visual_audit(std::uint64_t picture) noexcept;

void scene_close_visual_roster(std::int64_t game_ns);

std::optional<VisualPublication> take_visual_scene(std::uint64_t picture,std::uint64_t layout,std::int64_t game_ns);

bool scene_accepts_authored(std::uint64_t generation) noexcept;

bool scene_append(std::uint64_t generation, std::shared_ptr<const void> owned, RecordSceneWork record,
                  SceneDepthAccess depth,const ::at1::effect_author::Group *recipe,
                  std::shared_ptr<const ::at1::vulkan_scene::EffectRenderer::Recording> resident);

bool scene_pending();
bool scene_needs_encoder() noexcept;
bool scene_has_logical_prefix(std::uint32_t upto) noexcept;
bool scene_encoded_work() noexcept;

bool scene_before(std::uint32_t command);

void scene_commit_party_group(live::PartyRecording &g,bool prepare,std::span<ScenePartyParam> params);

void scene_commit_party(bool prepare,std::span<ScenePartyParam> params={});

void scene_prepare(std::span<ScenePartyParam> params);

// Only explicit native-resource draws consume the source raster buffers.
// A visual publication keeps its own persistent geometry and never uploads
// an unused second copy of every source vertex or material row.
void ensure_source_raster_upload();

} // namespace ps2::renderer::gpu::hw
