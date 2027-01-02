#pragma once

#include "visual.hpp"
#include "prepared_vertex_cache.hpp"
#include "../../world_retirement_pages.hpp"

namespace ps2::renderer::gpu::hw {
namespace live {

struct SceneShadow {
    At1VkTexture texture{};
    ::at1::vulkan::UploadReceipt initialization;
    std::uint64_t bytes{};
    std::uint64_t recording{};
    SceneShadow() = default;
    SceneShadow(const SceneShadow &) = delete;
    void reset() {
        if (texture) at1VkTextureRelease(std::exchange(texture,nullptr));
        initialization={};
        g_scene_shadow_bytes-=std::exchange(bytes,0);
    }
    ~SceneShadow() { reset(); }
};

using SceneColorStorage=std::shared_ptr<std::remove_pointer_t<At1VkTexture>>;

using WorldVertexPages=PreparedVertexPages;


struct Gen {
    std::uint64_t color_resource{};
    std::shared_ptr<const SceneSurfaceValue> saved_color;
    SceneCheckpointPlane checkpoint_color;
    std::optional<std::uint8_t> uniform_alpha;
    // Canvas can paint a physical color bank while keeping its alpha uniform.
    bool masked_canvas_ink{};
    // The writable tape itself carries its epoch, chart and depth frontier.
    std::shared_ptr<OwnedScene> motion;
    OwnedScene::SourcePaint source_paint;
    std::shared_ptr<const OwnedScene> published_scene;
    std::shared_ptr<const OwnedScene> pending_visual;
    bool visual_dirty{};
    void discard_deferred() {
        if (depth_owner && depth_owner->pending_color==this) depth_owner->pending_color=nullptr;
        visual_dirty=false;
    }
    void defer_visual(std::shared_ptr<const OwnedScene> scene) {
        if (!scene) throw std::runtime_error("Native deferred surface has no scene owner");
        if (depth_owner && depth_owner->pending_color==this) depth_owner->pending_color=nullptr;
        if (scene->uses_shared_source_depth()) {
            depth_owner->pending_color=this;
            depth_owner->pending_recipe=scene;
        }
        source_paint={};
        pending_visual=std::move(scene);
        visual_dirty=true;
    }
    // Index of the latest queued read, invalidated by a new operation on this
    // generation. Indices must be revalidated against the current tape.
    std::size_t visual_read_op = std::size_t(-1);
    bool requires_visual_scene{};
    std::uint64_t encounter_field{}; // verified Qmap field view of the current color
    at1::dialogue_scene::Receipt dialogue_paint;
    at1::presented_geometry::Roster pointer_roster;
    std::shared_ptr<const at1::presented_geometry::Source> pointer_author;
    desktop_input::GeometryReceipt pointer_geometry;
    std::uint64_t pointer_write_frame{};
    struct PortraitPaint {
        at1::dialogue_scene::PortraitLink link;
        at1::ui_coordinates::DisplayMetrics display;
    };
    std::array<PortraitPaint,2> portrait_paint;
    std::size_t last_motion_op{}; // one-based index of the latest typed draw on the live tape
    ResourcePrefixStamp motion_clean_color; // follows the actual native color bank, including COW
    bool motion_alpha_from_mover{};
    int w = 0, h = 0;
    std::uint32_t logical_w = 0, logical_h = 0, scale = 0;
    bool widescreen = false;
    bool obsolete_extent = false;
    // The render owner changes the layout epoch at a cut. Untouched banks
    // keep their last writer, including its immutable visual operands.
    std::uint64_t admitted_layout=authored_scene::layout.load(std::memory_order_relaxed);
    bool chart_pending = false;
    float x_scale = ::at1::camera::classic_x_scale;
    SurfaceLayout surface_layout{};
    std::uint64_t source_snapshot_bytes = 0;
    std::uint64_t id = 0;  // never reused, so a cached bind group can name the picture it samples
    // A chart/depth generation may change without replacing its color
    // allocation. Earlier ordered operations keep their original Gen and Z.
    SceneColorStorage color_storage;
    At1VkTexture color = nullptr, depth = nullptr;
    // A physical RGB result survives a logical clear that nobody observed.
    // Keep the proof with its backing allocation as display banks rotate.
    struct BackdropPixels {
        std::weak_ptr<const void> words;
        float x_scale{};
        bool surround{};
        std::array<std::uint8_t,4> clear{};
        std::shared_ptr<std::atomic_bool> submitted;
    } backdrop_pixels;
    std::weak_ptr<const void> sealed_color;
    std::uint64_t sealed_color_serial{};
    std::shared_ptr<SceneDepth> depth_owner;
    At1VkTexture source_snapshot = nullptr;
    std::array<float,4> raster_view{};
    std::uint64_t raster_view_offset{}; // byte offset in the current prepared scene upload
    At1VkDescriptorSet ordered_feedback{};
    std::array<At1VkTexture,3> ordered_feedback_views{};
    At1VkDescriptorSet field_color_input{};
    At1VkTexture field_input_view{};
    At1VkDescriptorSet bind_field_color(At1VkTexture output) {
        if (field_color_input && output==field_input_view) return field_color_input;
        if (!(at1VkTextureGetUsage(output)&At1VkTextureUsage_InputAttachment)) return nullptr;
        auto entry=At1VkDescriptorSetEntry{};entry.binding=6;entry.textureView=output;
        auto next=make_group(g_gpu.ctx->device,g_gpu.local_color_layout,{&entry,1});
        if (!next) return nullptr;
        if (field_color_input) at1VkDescriptorSetRelease(field_color_input);
        field_input_view=output;field_color_input=next;
        return next;
    }
    bool supports_ordered_feedback(At1VkTexture output,At1VkTexture floating) const {
        const auto &z=*depth_owner;
        const auto usage=g_gpu.map_ordered_local ? At1VkTextureUsage_InputAttachment : At1VkTextureUsage_Storage;
        const auto raw_usage=z.integer ? at1VkTextureGetUsage(z.integer) :
            At1VkTextureUsage_Storage|(g_gpu.covered_field_pl ? At1VkTextureUsage_InputAttachment : 0u);
        return at1VkTextureGetFormat(output)==At1VkTextureFormat_RGBA8Unorm &&
            (at1VkTextureGetUsage(output)&usage) && (raw_usage&usage) &&
            (g_gpu.map_ordered_local || (at1VkTextureGetFormat(floating)==At1VkTextureFormat_D32Float &&
                (at1VkTextureGetUsage(floating)&At1VkTextureUsage_Sampled)));
    }
    At1VkDescriptorSet bind_ordered_feedback(At1VkTexture output,At1VkTexture floating) {
        const auto &z=*depth_owner;
        // A visual picture may own a different D32 view from the source bank.
        // The pre-shading lower bound must be the attachment of this exact pass.
        const std::array views{output,z.integer,g_gpu.map_ordered_local ? nullptr : floating};
        if (ordered_feedback && ordered_feedback_views==views) return ordered_feedback;
        if (ordered_feedback) at1VkDescriptorSetRelease(std::exchange(ordered_feedback,nullptr));
        const auto usage=g_gpu.map_ordered_local ? At1VkTextureUsage_InputAttachment : At1VkTextureUsage_Storage;
        if (at1VkTextureGetFormat(output)!=At1VkTextureFormat_RGBA8Unorm ||
            at1VkTextureGetFormat(z.integer)!=At1VkTextureFormat_R32Uint ||
            !(at1VkTextureGetUsage(output)&usage) || !(at1VkTextureGetUsage(z.integer)&usage)) return nullptr;
        if (!g_gpu.map_ordered_local &&
            (at1VkTextureGetFormat(floating)!=At1VkTextureFormat_D32Float ||
             !(at1VkTextureGetUsage(floating)&At1VkTextureUsage_Sampled))) return nullptr;
        At1VkDescriptorSetEntry entries[]{At1VkDescriptorSetEntry{},At1VkDescriptorSetEntry{},At1VkDescriptorSetEntry{}};
        entries[0].textureView=views[0];
        entries[1].binding=1; entries[1].textureView=views[1];
        entries[2].binding=2; entries[2].textureView=views[2];
        ordered_feedback=make_group(g_gpu.ctx->device,g_gpu.map_ordered_target_layout,
            std::span(entries).first(g_gpu.map_ordered_local ? 2 : 3));
        ordered_feedback_views=views;
        return ordered_feedback;
    }
    void release_source_snapshot() {
        if (source_snapshot) at1VkTextureRelease(std::exchange(source_snapshot,nullptr));
        g_scene_shadow_bytes-=std::exchange(source_snapshot_bytes,0);
    }
    ~Gen() {
        discard_deferred();
        if (field_color_input) at1VkDescriptorSetRelease(field_color_input);
        if (ordered_feedback) at1VkDescriptorSetRelease(ordered_feedback);
        release_source_snapshot();
    }
};

void materialize_visual_surface(At1VkEncoder,Gen &,bool observed=false);
void materialize_shared_depth(At1VkEncoder,SceneDepth &);

void pointer_color_write(Gen &g,std::uint64_t source);
inline void pointer_color_revoke(Gen &g) {
    g.checkpoint_color={};
    g.pointer_author.reset();g.pointer_geometry.reset();g.pointer_roster={};g.pointer_write_frame=0;g.dialogue_paint={};
}

enum class SceneForkReason : std::uint8_t { target_rebind, world_color, world_motion_depth,
    raster_color, raster_auxiliary, raster_motion_depth, canvas, rgb24, authored, count };

struct LOp {
    enum Kind { Draw, World, WorldUv, Copy, SourceCopy, SceneSeal, SceneFork, LayoutCut, SurfaceResize, SurfaceRestore, SceneCanvas, Authored, Absorbed, SurfaceRgb24, VisualResolve } kind = Draw;
    std::uint32_t after = 0;
    Gen *g = nullptr, *src = nullptr;
    Gen *resize_depth = nullptr; // authoritative source, null when the target already owns current Z
    SurfaceLayout surface_layout{};
    SceneForkReason fork_reason{};
    bool full_color_overwrite = false, full_rgb_overwrite = false;
    bool overwrite_canvas_bank{};
    bool reads_fork_alpha = false;
    bool initialize_replaced_color = false;
    bool source_live_bank{}; // SceneSeal owns current or awaiting source work
    std::uint64_t picture{}, picture_layout{}; // only SceneSeal, before scene_extent
    std::uint64_t motion_epoch{};
    std::optional<std::array<std::uint8_t,4>> motion_clear; // full RGBA + Z=0 overwrite
    std::uint32_t param = 0;
    std::optional<std::uint32_t> run; // Draw owns one raster run or only attachment clears.
    bool read_shared_depth = false; // VisualResolve orders a read of both resource identities
    bool motion_marked = false, motion_owner_written = false;
    bool motion_seed = false;
    bool motion_reset_color = false, motion_reset_z = false; // complete original solid coverage
    bool full_exact_depth_write = false; // paired native raster replaces the entire plane unconditionally
    bool motion_full_solid = false; // Full coverage alone does not grant overwrite authority.
    std::uint64_t canvas_content_key{};
    bool canvas_preserve_alpha{};
    at1::native_ui::VisualOwner canvas_owner{};
    bool ui_canvas = false; // authored color-only ink, independent of packed source memory
    std::uint32_t rect[4] = {};
    bool destination_snapshot = false;
    std::uint8_t snapshot_consumer_distance{}; // Copy/SourceCopy to its owning Draw
    bool copy_color = true, copy_exact_depth = false; // Copy only; independent destination planes
    bool backdrop = false, clear_color = false, clear_depth = false;
    std::uint32_t clear_rgba{}; // RGBA bytes as stored by the color attachment
    std::uint16_t snapshot_probe = 0;
    At1VkDescriptorSet canvas_group = nullptr;
    // Single draws stay inline. Only runs own an earlier contiguous prefix.
    std::shared_ptr<WorldInstance> world;
    std::size_t world_first{};
    std::uint32_t world_count{};
    template<class F> void for_each_world(F visit) const;
    std::shared_ptr<scene_source::WorldUvValue> world_uv;
    std::shared_ptr<const SceneSurfaceValue> surface;
    std::shared_ptr<const std::vector<std::uint32_t>> rgb24;
    ::at1::display_resources::RasterBand sampled_color;
    ::at1::display_resources::RasterLease rgb24_raster;
    bool rgb24_surround=false;
    ::at1::display_resources::RasterGrid rgb24_grid{};
};

bool retains_raster_draw(const LOp &op);

inline bool owns_motion_prefix(const LOp &op) noexcept {
    const auto &g=*op.g;
    return g.motion && g.depth_owner && g.motion->continuity==op.motion_epoch &&
        g.motion->depth_revision==g.depth_owner->motion_revision && g.motion->layout_generation==op.picture_layout;
}

// Conditions are checked at the ordered cursor, after the operations that
// establish or revoke the retained owner. An adjacent retained feedback
// pair appends its copy recipe and consumer as one logical step.
bool logical_source_step(std::span<const LOp> suffix,std::uint32_t upto) noexcept;

inline void retain_source_copy(OwnedScene &scene,const LOp &op) {
    scene.actions.emplace_back(OwnedScene::Copy{{op.rect[0],op.rect[1],op.rect[2],op.rect[3]}});
    scene.actions_changed();
    scene.has_source_copy=true;
}

struct SceneForkReplacement {
    LOp *initialize{};
    const LOp *barrier{};
    bool inherit_alpha{};
};

// Inspect only operations this encode call can execute. A seal, new source
// copy, sampled draw, or unrecognized operation keeps the preserving copy.
// An empty depth clear may lead the replacement; initialize its color Load
// without changing either the depth clear or the source motion recipe.
SceneForkReplacement fork_replacement(std::span<LOp> suffix,std::uint32_t upto,const Gen &destination);

struct ResizeReplacement {
    bool color{},depth{};
    const LOp *writer{};
};

// Prove replacement independently for each plane. A full color overwrite
// does not need the old RGB/A just because it still tests the preserved Z.
// Conversely an unconditional depth clear does not consume historical Z.
// Stop at any operation that could observe either destination plane.
ResizeReplacement resize_replacement(std::span<LOp> suffix,std::uint32_t upto,const LOp &resize);

enum class SceneForkBarrier : unsigned { encode_end, encode_boundary, color_reader, snapshot, raster_rgb24,
    raster, world, other, count };

SceneForkBarrier scene_fork_barrier(const LOp *op,std::uint32_t upto,const Gen &destination);

struct SceneWork {
    Context ctx{};
    FeedbackCache<SceneShadow,4> feedback_cache;
    std::vector<std::unique_ptr<Gen>> retired;
    SpareBackings<Gen,4> recycled;
    std::vector<Vtx> vertices;
    std::vector<std::uint32_t> setups;
    std::uint64_t raster_setup_bytes{};
    struct RasterView { std::array<float,4> values;std::uint64_t offset; };
    std::vector<RasterView> raster_views;
    using MaterialSource=std::variant<std::monostate,native_image::TextureLease,std::shared_ptr<const ::at1::image::Data>>;
    std::vector<MaterialSource> material_sources;
    std::vector<Run> runs;
    std::vector<LOp> ops;
    std::vector<std::shared_ptr<WorldInstance>> world_draws;
    std::size_t planned_clears{}, device_work_end{};
    struct WorldResourceKey {
        std::uint64_t lifetime{},resource{},variant{};
        bool operator==(const WorldResourceKey &) const = default;
    };
    using WorldKey=std::pair<std::uint64_t,std::uint64_t>;
    struct WorldHash {
        std::size_t operator()(WorldKey key) const noexcept {
            const std::array words{key.first,key.second};
            return XXH3_64bits(words.data(),sizeof(words));
        }
        std::size_t operator()(WorldResourceKey key) const noexcept {
            const std::array words{key.lifetime,key.resource,key.variant};
            return XXH3_64bits(words.data(),sizeof(words));
        }
    };
    WorldMeshCache<WorldResourceKey,scene_source::WorldGeometry,WorldMesh,WorldHash> world_resources;
    using WorldInstancePool=PublicationPool<WorldInstance,8>;
    struct WorldState {
        decltype(world_resources)::Cursor mesh;
        std::shared_ptr<const WorldProgram> program;
        std::shared_ptr<WorldMaterial> material;
        std::array<std::uint32_t,kSceneRasterWords> material_setup{};
        std::uint32_t material_mip_policy{};
        std::optional<std::array<std::int32_t,4>> material_atlas_cell;
        std::shared_ptr<const scene_source::WorldGeometry> material_geometry;
        bool material_qmap{},material_authored_chart{};
        Look admission_look;
        std::uint32_t material_projection{};
        bool static_texture{};
        std::array<std::uint32_t,4> scissor_chart{},scissor{};
        // Only the last reader can return a publication to this bounded
        // idle stash. Queued scenes own their leases independently, so
        // admission neither scans nor evicts the live source backlog.
        std::shared_ptr<WorldInstancePool> instances;
        static std::uint32_t address(const WorldKey &key) {return std::uint32_t(key.second);}
        void retire(const WorldRetirementLookup &lookup) {
            if(instances)instances->retire(
                [&](std::uint64_t resource){return lookup.contains(std::uint32_t(resource));},
                [](const WorldInstance &value){return value.source.object.resource;});
        }
    };
    using WorldPublications=ScenePublications<WorldKey,WorldState,WorldHash>;
    WorldPublications world_states;
    // Index immutable replacements independently of mutable world instances.
    // Only actual material/history leases keep their GPU allocations alive.
    struct WorldImageKey {
        std::uintptr_t image{};
        std::array<std::uint32_t,7> descriptor{};
        bool exact_alpha{};
        auto operator<=>(const WorldImageKey &) const = default;
    };
    WeakSceneIndex<WorldImageKey,const WorldImage> world_images;
    std::array<SceneBuffer,3> world_sample_pose_pages,world_indirect_input_pages,effect_camera_pages;
    WorldVertexPages world_vertex_pages;
    struct Effect { OwnedScene::Authored resident; std::uint64_t layout; };
    struct Callback { std::shared_ptr<const void> owned; RecordSceneWork record; };
    using AuthoredWork=std::variant<Effect,Callback>;
    std::vector<AuthoredWork> authored;
    // Composition admission and geometry storage outlive submit-local commands.
    // Epoch changes retire a replaced world or device, never an output frame.
    std::vector<std::shared_ptr<OwnedScene>> visual_compositions;
    SceneGeometryHistory<OwnedScene::Geometry,1024,256> visual_geometry;
    struct VisualRosterEntry {
        OwnedScene::World world;
        std::size_t ordinal{};
        std::uint64_t seen{};
        std::int64_t resource_since{};
    };
    using VisualRoster=std::unordered_map<WorldKey,VisualRosterEntry,WorldHash>;
    VisualRoster visual_roster;
    // The usual publication visits the preceding roster in order. Checked
    // hints are not owners and cannot outlive this roster or affect retirement.
    SceneRosterOrder<VisualRoster> visual_order;
    void clear_visual_roster() {
        visual_order.clear();visual_roster.clear();
    }
    // A competing physical plane does not become valid between adjacent
    // World writes unless a bank has a new depth publication.
    std::weak_ptr<SceneDepth> invalidated_depth_owner;
    void reset_depth_write_proof() {invalidated_depth_owner.reset();}
    struct CanvasRosterEntry {
        OwnedScene::Canvas canvas;
        std::size_t ordinal{};
        std::uint64_t seen{};
        std::size_t occurrences{}; // counted by the first piece of each owner
    };
    // An authored widget may emit several ordered pieces with the same logical owner.
    // Each occurrence needs its own visibility/content history, even when it overlaps.
    std::map<std::pair<at1::native_ui::VisualOwner,std::size_t>,CanvasRosterEntry> canvas_roster;
    std::uint64_t visual_roster_revision{},closed_roster_revision{};
    OwnedScene::Chart visual_roster_chart{};
    std::optional<std::int64_t> visual_roster_end;
    std::uint64_t motion_epoch{1}, motion_audit{};
    std::optional<VisualPublication> sealed_motion;
    std::weak_ptr<const OwnedScene> last_live_visual;
    struct ReplayFeedback : ReplayImages<SceneContext,SceneShadow> {
        At1VkDescriptorSet qmap_input{};
        ~ReplayFeedback() {if(qmap_input)at1VkDescriptorSetRelease(qmap_input);}
    };
    struct ReplayScratch {
        At1VkDevice device{};
        std::uint32_t width{},height{};
        ::at1::vulkan::UploadReceipt initialization;
        std::unique_ptr<ReplayFeedback> feedback;
        ScenePrefixCache<OwnedScene::FieldPrefix,::at1::vulkan_scene::VisualTarget,4> prefixes;
    } replay_scratch;
    std::unique_ptr<ReplayFeedback> source_replay;
    // Superseded colors reconstruct against their own temporary depth.
    // This one extent is reused in source order and is never published as Z.
    std::unique_ptr<Gen> source_depth;
    ::at1::vulkan::UploadReceipt source_depth_initialization;
    // A depth consumer can outlive its original color or follow a color-only
    // restore. Only that reader needs this private RGBA intermediate.
    std::unique_ptr<Gen> source_color;
    ::at1::vulkan::UploadReceipt source_color_initialization;
    // Consecutive source reads can extend the actual attachment frontier.
    // A just-captured seed still occupies these planes before its first draw.
    // Any intervening physical writer or encoder handoff ends the proof.
    struct AppliedRaster {
        At1VkEncoder encoder{};
        Gen *surface{};
        const OwnedScene *scene{}; // null for a fresh three-plane zero clear
        std::size_t draws{};
        std::array<At1VkTexture,3> planes{};
        const OwnedScene::Seed *captured_seed{};
        std::uint64_t seed_revision{};

        AppliedRaster()=default;
        AppliedRaster(At1VkEncoder enc,Gen &g,const OwnedScene *recorded,std::size_t count)
            : encoder(enc),surface(&g),scene(recorded),draws(count),planes{g.color,g.depth_owner->integer,g.depth} {}
        bool matches(At1VkEncoder enc,Gen &g) const {
            return encoder==enc && surface==&g && planes==std::array{g.color,g.depth_owner->integer,g.depth};
        }
        bool contains_seed(const OwnedScene &recorded) const {
            return captured_seed && scene==&recorded && recorded.seed.get()==captured_seed &&
                recorded.seed->revision==seed_revision;
        }
    } applied_raster;
    struct FeedbackResources : OrderedSceneStorage<OwnedScene::Seed> {
        At1VkDevice device{};
    } feedback_resources;
    struct CanvasStorage : OrderedSceneStorage<HeldCanvasInk> {
        struct Source { std::shared_ptr<const at1::native_ui::InkGeometry> geometry; std::uint32_t tint; };
        std::vector<Source> outlines;
        std::uint64_t epoch{};
    } canvas_storage;
    SceneCaptureReceipt capture_receipt;
    auto &pending_capture() {
        if (!capture_receipt) capture_receipt=std::make_shared<std::atomic_bool>(false);
        return capture_receipt;
    }
    std::vector<std::shared_ptr<const void>> sealed_colors;
    std::size_t cursor = 0;
    std::uint32_t at = 0;
    bool prepared = false;
    bool encoded_work = false;
    bool source_raster_uploaded = false;
    std::uint64_t render_gen = 1;
    At1VkBuffer vbuf = nullptr, sbuf = nullptr, dummy_buf = nullptr;
    std::uint64_t vcap = 0, scap = 0;
    At1VkTexture dummy_tex = nullptr, dummy_depth = nullptr;
    std::uint64_t cap_bytes = 768ull << 20;
};
extern SceneWork LV;
template<class F> inline void LOp::for_each_world(F visit) const {
    if (world_count>1)
        for (const auto &node:std::span(LV.world_draws).subspan(world_first,world_count-1)) visit(node);
    visit(world);
}


// Authored effects write the scene's canonical D32 attachment. Export is
// deferred until an explicit integer reader, never eagerly after an effect.
struct SceneAuthoredDepth {
    SceneDepth &target;
    At1VkTexture floating;
    unsigned width,height;
    bool writes;

    void before(At1VkEncoder encoder) const {
        // A saturated 32-bit integer can carry information absent from D32.
        // Publish an intervening change before another authored group could
        // return that texel to the same float value. Ordinary <=24-bit scene
        // depth has no such history dependency.
        if (writes && !target.z24_range)
            target.ensure_integer(encoder,width,height,floating);
    }
    void after() const {
        if (writes) target.mark_native_depth_write();
    }
};

extern SurfaceResampler surface_resampler;
void release_retired_texture_bindings(const std::shared_ptr<DecodedTexture> &);

extern SceneOutput scene_output;

// A surface has one owner irrespective of whether it is the active writer or
// a retained scanout. Switching roles never copies the raster proof or moves
// its generation into a second representation.
struct SceneTarget {
    std::unique_ptr<Gen> gen;
    bool valid{}, depth{};
    std::uint32_t triangles{},rgba8_draws{},sprites{},canvases{};
    bool non_movie_source{},awaiting_source{},wide_clear{};
    bool owned() const { return valid && bool(gen); }
    void invalidate() {
        valid=depth=awaiting_source=wide_clear=false;
    }
};

struct Scene {
    bool on=false;
    std::uint64_t source_frame{};
    bool non_movie_source{};
    SceneTarget unbound;
    SceneTarget *writer=&unbound;
    SceneTarget &target() { return *writer; }
    const SceneTarget &target() const { return *writer; }
    void detach() { writer=&unbound; }
    SceneOutput chart() const {
        const auto *g=target().gen.get();
        return g ? SceneOutput{unsigned(g->w),unsigned(g->h),g->logical_w,g->logical_h,g->widescreen,g->x_scale} : scene_output;
    }
    std::uint32_t culprit[6] = {};
    bool selection_allows_motion = false;
    bool selection_allows_pointer = false;
    bool selection_live=false;
    Gen *selection = nullptr;

};
extern Scene SC;

extern std::map<std::uint64_t, SceneTarget> native_targets;
// Every lookup resolves through the registry, including the selected writer.
// Invalidated generations may remain leased by earlier queued commands.
inline SceneTarget *surface_target(std::uint64_t resource) {
    auto &writer=SC.target();
    if(writer.gen && writer.gen->color_resource==resource)return writer.owned() ? &writer : nullptr;
    auto entry=native_targets.find(resource);
    return entry!=native_targets.end() && entry->second.owned() ? &entry->second : nullptr;
}
inline SceneTarget *retained_color(std::uint64_t resource) {
    auto *target=surface_target(resource);
    return target!=SC.writer ? target : nullptr;
}
// Bulk replacement can withdraw a registration while earlier work still owns
// its bank. Only those withdrawn identities need a later handoff check.
extern std::vector<std::uint64_t> withdrawn_targets;
extern std::vector<SceneSurfaceBinding> source_surfaces;
extern ::at1::display_resources::Lease registered_display;
extern std::map<std::uint64_t, std::shared_ptr<const SceneSurfaceValue>> saved_colors;
extern std::map<std::uint64_t, std::shared_ptr<const SceneSurfaceValue>> saved_depths;
extern std::map<std::uint64_t, std::weak_ptr<const void>> surface_owners;
// Borrow the retained owners in the original order. Callers may update a
// bank, but do not insert or erase targets during the traversal.
inline auto retained_scenes() {
    return std::views::values(native_targets) | std::views::filter([](const SceneTarget &target) {
        return &target!=SC.writer;
    });
}

// A committed batch on a shared physical Z owner updates all its color
// banks, including those not currently selected for draws. This restores
// only the exact same texture lease and layout, never a coincidental address.
void publish_shared_depth();

// A depth writer invalidates older planes with the same shared identity.
void publish_depth_write(bool depth);

// Handles index the still-mutable scene recording; the original values stay
// in LV. Each handle describes only the compatible shifted alternative.
inline constexpr std::size_t kNoPortraitField = std::size_t(-1);
constexpr float portrait_shift(at1::hud_source::Family side,unsigned width,float scale) {
    const auto inset=static_cast<float>(::at1::camera::project_x(0,width,scale));
    if (side==at1::hud_source::Family::portrait_left) return -inset;
    if (side==at1::hud_source::Family::portrait_right) return inset;
    return 0;
}

constexpr std::uint32_t portrait_sampling_phase(float shift,float scale) {
    return at1::ui_coordinates::source::sampling_phase(shift,scale).offset;
}
struct PortraitPiece {
    std::size_t vertex = 0, run = 0, draw = 0;
    std::size_t phase = kNoPortraitField, copy = kNoPortraitField;
    std::uint32_t sampling_phase{};
    std::array<float,6> x{};
    std::array<std::uint32_t,4> copy_rect{};
};
using PortraitTarget = SceneSurfaceBinding;
inline PortraitTarget portrait_target(const Gen *g) {
    if(!g || !g->depth_owner)return {};
    return {g->color_resource,g->depth_owner->resource,g->surface_layout.color_format,
        g->surface_layout.depth_format,g->logical_w,g->logical_h};
}
inline PortraitTarget portrait_target() {return portrait_target(SC.target().gen.get());}
struct PortraitGroup {
    at1::hud_source::Vertex source{};
    std::uint64_t recording = 0, gen = 0;
    PortraitTarget target{};
    unsigned count = 0;
    std::size_t seal = kNoPortraitField;
    bool retained() const {
        return seal==kNoPortraitField && (!SC.target().gen || SC.target().gen->color_resource!=target.color);
    }
    std::array<PortraitPiece,kScenePortraitLimit> pieces;
};
struct ScenePortraits {
    std::array<PortraitGroup, 8> groups;
    std::uint64_t recording = 1, newest = 0, epoch = 0;
    bool closed = false;
};
extern ScenePortraits scene_portraits;

namespace party_coords = at1::ui_coordinates::source;
inline constexpr unsigned kScenePartyParts = 160; // four full cards, gauges and ink
inline constexpr std::size_t no_party_field = std::size_t(-1);
struct PartyPiece {
    party_coords::Rect bounds{}; // GS 12.4, before native projection
    std::size_t op{}, run{}, vertex{};
    std::size_t phase = no_party_field, copy = no_party_field;
    bool canvas{}, card{}, wide_panel{};
};
struct PartyRecording {
    ScenePartyTicket ticket{};
    std::uint64_t gen{};
    PortraitTarget target{};
    Gen *attachment{};
    std::size_t end=no_party_field;
    unsigned width{}, height{};
    unsigned count{};
    bool retained() const { return !SC.target().gen || SC.target().gen->color_resource!=target.color; }
    std::array<PartyPiece, kScenePartyParts> parts{};
    void discard() { count=0; attachment=nullptr; end=no_party_field; }
};
struct PartyRecordings {
    // Current color/depth, up to two handoff banks, and one completed batch.
    std::array<PartyRecording,4> groups;
    std::uint64_t epoch{}, newest{};
    bool closed{};
    void discard() { for (auto &g:groups) g.discard(); }
    void discard_unfinished_picture(bool include_retained=false) {
        for (auto &g:groups) if(!g.attachment && (include_retained || !g.retained())) g.discard();
    }
};
extern PartyRecordings scene_party;

void scene_party_record(const ScenePartyPart &part, const PartyPiece *piece);

struct PartyIntake {
    std::span<const ScenePartySprite> parts;
    bool ordinals_valid, accepted=false;
    std::size_t next{};
    const ScenePartyPart *at(unsigned i) {
        if (!ordinals_valid) return nullptr;
        while (next<parts.size() && parts[next].primitive<i)
            scene_party_record(parts[next++].part,nullptr);
        return next<parts.size() && parts[next].primitive==i ? &parts[next].part : nullptr;
    }
    void admit(const PartyPiece &piece) { scene_party_record(parts[next++].part,&piece); }
    ~PartyIntake() {
        if (!accepted) next=0;
        while (next<parts.size()) scene_party_record(parts[next++].part,nullptr);
    }
};

enum class PortraitDiscard { Current, Unsealed, All };
inline void scene_portrait_discard(PortraitDiscard which) {
    for (auto &g : scene_portraits.groups)
        if (which == PortraitDiscard::All || (g.seal == kNoPortraitField &&
            (which == PortraitDiscard::Unsealed || !g.retained()))) g.count = 0;
}

SceneTarget *scene_portrait_owner(const PortraitGroup &g);

inline void scene_portrait_forget(const SceneTarget &s) {
    if (!s.gen) return;
    for (auto &g : scene_portraits.groups)
        if (g.count && g.gen == s.gen->id) g.count = 0;
}

void scene_portrait_record(const ScenePortrait &ticket, const PortraitPiece *piece);

// Refusals and skipped primitives still spend their source intent. On a
// whole-batch rollback, withdraw any handles previously recorded by the loop.
struct PortraitIntake {
    std::span<const ScenePortrait> tickets;
    std::size_t next = 0;
    bool ordinals_valid, accepted = false;
    const ScenePortrait *at(std::uint32_t i) {
        if (!ordinals_valid) return nullptr;
        while (next < tickets.size() && tickets[next].primitive < i)
            scene_portrait_record(tickets[next++], nullptr);
        return next < tickets.size() && tickets[next].primitive == i ? &tickets[next] : nullptr;
    }
    void admit(const PortraitPiece &piece) { scene_portrait_record(tickets[next++], &piece); }
    ~PortraitIntake() {
        if (!accepted) next = 0;
        while (next < tickets.size()) scene_portrait_record(tickets[next++], nullptr);
    }
};

void scene_portrait_close(bool prepare);

} // namespace live
} // namespace ps2::renderer::gpu::hw
