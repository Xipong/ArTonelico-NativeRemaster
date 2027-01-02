#pragma once

#include "raster.hpp"
#include "raster_projection.hpp"
#include "scene_depth.hpp"
#include "native_resident_geometry.hpp"
#include "scene_storage.hpp"

namespace ps2::renderer::gpu::hw {

namespace live {
namespace local {}
using namespace local;
struct SurfaceLayout {
    std::uint64_t color_resource{},depth_resource{};
    std::uint32_t color_format{},depth_format{};
    std::uint32_t logical_w{},logical_h{},width{},height{},scale{1},x_projection{};
    bool color{},depth{};
    bool operator==(const SurfaceLayout &) const = default;
    bool valid() const noexcept {return color_resource && depth_resource && logical_w && logical_h && width && height;}
    auto key() const noexcept {return std::pair{color_resource,depth_resource};}
};
extern std::uint64_t g_scene_shadow_bytes;

struct ResourcePrefixStamp {
    std::uint64_t epoch{},layout{};
    bool operator==(const ResourcePrefixStamp &) const = default;
};
using ::ps2::renderer::gpu::hw::SeedDepthValue;
struct SeedDepthPrefix {
    ResourcePrefixStamp stamp;
    std::uint64_t revision{};
    std::optional<SeedDepthValue> value;
    std::optional<SeedDepthValue> at(ResourcePrefixStamp current,std::uint64_t version) const noexcept {
        if(stamp==current && revision==version) return value;
        return {};
    }
};
std::optional<SeedDepthValue> full_z16s_seed(std::span<const Vtx> vertices,
        std::span<const std::uint32_t,4> scissor,unsigned w,unsigned h,unsigned lw,unsigned lh,
        unsigned zpsm,unsigned mask,unsigned origin,bool sloped,bool fragment_z) noexcept;

struct Gen;
struct OwnedScene;
extern NativeDepthSync native_depth_sync;
struct SceneContext {
    static At1VkDevice device() {return g_gpu.ctx->device;}
    static bool integer_input() {return g_gpu.covered_field_pl!=nullptr;}
    static NativeDepthSync &sync() {return native_depth_sync;}
};

struct SceneDepth : SceneDepthPlanes<SceneContext> {
    // Z owns its immutable recipe independently of any color generation.
    // A still-dirty color may share one replay with the depth consumer; this
    // hint never supplies the recipe's lifetime or proves that Z was read.
    Gen *pending_color{};
    std::shared_ptr<const OwnedScene> pending_recipe;
    void clear_pending() {
        pending_color=nullptr;
        pending_recipe.reset();
    }
    std::shared_ptr<const SceneSurfaceValue> saved;
    std::uint64_t resource{},last_writer_color{};
    // The same physical Z plane can be shared by several color banks.
    std::uint64_t motion_revision{};
    ResourcePrefixStamp motion_clean_z; // proved overwrite, before any marked writer
    SeedDepthPrefix seed_depth_prefix;
};

bool screen_writes_zero_depth(const Run &run,const std::uint32_t *setup) noexcept;

inline std::uint32_t screen_depth_upper_bound(const std::uint32_t *setup) noexcept {
    // A flat Screen primitive writes its clamped integer origin. A wide
    // Z format alone does not invalidate a previously certified Z16 plane.
    return setup[raster_word::sloped_depth] ? setup[23] : std::min(setup[raster_word::depth],setup[23]);
}

struct SceneBindingKey;
template<unsigned Ways,unsigned Sets>
using DescriptorBindings=DescriptorCache<SceneBindingKey,DecodedTexture,Ways,Sets>;
using SceneBindings=DescriptorBindings<8,1>;
struct WorldFloorClip;

using SceneBuffer=NativeResidentGeometry::Buffer;
extern NativeResidentGeometry world_geometry_pages;

// CPU line rejection owns the exact local positions admitted with the GPU
// mesh. It does not borrow a vertex array at a later sampled presentation.
struct WorldLineClip {
    bool strip{};
    std::vector<scene_source::Vector> endpoints;

    WorldLineClip()=default;
    explicit WorldLineClip(const scene_source::WorldGeometry &geometry) {
        using Topology=scene_source::WorldTopology;
        strip=geometry.topology==Topology::line_strip;
        if(!strip && geometry.topology!=Topology::lines)return;
        if(!scene_source::valid_lease(geometry))return;
        endpoints.reserve(geometry.count);
        for(unsigned i=0;i<geometry.count;++i)
            endpoints.push_back(geometry.vertex(i).local);
    }

    std::span<const scene_source::Vector> verified(unsigned raster_count) const noexcept {
        const auto count=endpoints.size();
        if(count<2 || (!strip && count%2) || raster_count%6 ||
           raster_count/6!=(strip ? count-1 : count/2))return {};
        return std::span(endpoints);
    }
};
struct WorldSkinPrefix {
    std::shared_ptr<const scene_source::WorldNormalPrefixPlan> plan;
    std::size_t group{};
    unsigned count{},source_count{};
    mutable std::optional<WorldSkinPrefixPack> packing;
    mutable SceneBuffer storage;
    mutable NativeResidentGeometry::Ticket initialization;
    mutable std::uint32_t first_vec4{};
    const WorldSkinPrefixPack &pack() const {
        if(!packing)packing.emplace(plan->active_rows(group,count),source_count);
        return *packing;
    }
    bool present() const { return pack().size()!=0; }
    void admit(At1VkDevice device,At1VkEncoder encoder) const {
        if(!present())return;
        if(!storage) {
            auto reservation=world_geometry_pages.reserve(device,pack().size());
            pack().pack(reservation.words);
            first_vec4=reservation.first_word/4u;
            initialization=std::move(reservation.initialization);
            storage=std::move(reservation.storage);
        }
        world_geometry_pages.use(initialization,encoder);
    }
};
struct WorldMesh : WorldMeshTraits {
    std::shared_ptr<const scene_source::WorldGeometry> source;
    WorldLineClip line_clip;
    std::unique_ptr<WorldMeshPack> packing;
    mutable SceneBuffer storage;
    mutable NativeResidentGeometry::Ticket initialization;
    std::uint32_t count{};
    mutable std::uint32_t local_words{};
    mutable std::unique_ptr<WorldFloorClip> floor_clip;
    mutable std::shared_ptr<SceneBindings> uv_bindings;
    mutable std::shared_ptr<const WorldSkinPrefix> skin;

    unsigned rigid_ordinal(unsigned index) const noexcept {
        assert(index<rigid_triangles);
        return remapped_triangles ? packing->rigid_ordinal(index) : index;
    }

    void admit(At1VkDevice device,At1VkEncoder encoder) const;

    std::shared_ptr<const WorldSkinPrefix> skin_at(const scene_source::WorldGeometry &geometry) const {
        if(!geometry.normal_plan)return {};
        if(skin && skin->plan==geometry.normal_plan && skin->group==geometry.normal_group &&
            skin->count==geometry.count)return skin;
        auto prefix=std::make_shared<WorldSkinPrefix>();
        prefix->plan=geometry.normal_plan;prefix->group=geometry.normal_group;prefix->count=geometry.count;
        prefix->source_count=source_count;
        return skin=std::move(prefix);
    }
};
struct WorldImage {
    SceneReplacement source;
    bool exact_alpha{};
    // Admission owns the selected immutable pixels, not a sampled allocation.
    // The graphics owner resolves this shared image only when a consumer
    // needs its opacity or texels; unpublished/replaced scenes do no decoding.
    mutable std::shared_ptr<DecodedTexture> texture;
};
struct WorldMaterialPlan {
    pc_material::Material material;
    std::optional<pc_material::Proof> proof;
    // Borrowed from g_gpu.pc_pipelines. Every plan retires with its material
    // before the device clears that cache.
    mutable std::array<std::array<At1VkRenderPipeline,4>,world_path_count> pipelines{};
    mutable std::array<At1VkRenderPipeline,4> paired_repeat{};
    // Ordered coverage first pass, by [path][floating_input][repeat].
    mutable std::array<std::array<std::array<At1VkRenderPipeline,2>,2>,world_path_count> covered{};
    // Literal paired vertices, and local rosters by [signed_over][literal].
    mutable At1VkRenderPipeline paired_literal{};
    mutable std::array<std::array<At1VkRenderPipeline,2>,2> paired_roster{};
};
struct WorldMaterial {
    std::array<std::uint32_t,kHwSetup> setup{};
    Look look;
    pc_material::AuthoredRaster authored;
    std::optional<std::array<unsigned,4>> atlas_taps;
    pc_material::AlphaRange atlas_alpha;
    std::optional<qmap_alpha_support::Chart> qmap_chart;
    std::shared_ptr<const scene_source::WorldGeometry> qmap_geometry;
    std::unique_ptr<const qmap_alpha_support::LocalCoverage> qmap_support;
    // GPU setup ranges are admitted with the first raster consumer. Source
    // publication and exact material proofs keep only the CPU words above.
    SceneBuffer buffer;
    std::uint32_t setup_words{};
    // A fade can change coverage while an older draw still reads its setup.
    SceneBuffer mip_buffer;
    std::uint32_t mip_words{};
    // Source-pixel constants are only bound for this exact decoded lease.
    SceneBuffer uniform_texel_buffer;
    std::uint32_t uniform_texel_words{};
    std::shared_ptr<DecodedTexture> texture;
    native_image::TextureLease native_image;
    std::shared_ptr<const WorldImage> replacement;
    // Route preconditions of setup, native image and replacement. Those inputs
    // are fixed for a material's lifetime: a changed source builds a new one.
    // resolve_world_texture derives them once, before the first consumer.
    struct Routes {
        bool resolved{};
        bool stock_level_zero{};
        bool whole_image{};
        bool repeat_texture{};  // stock decoded view addressed by repeating ST/Q
        bool repeat_modulate{}; // stock owner half of repeat_modulate_material
        bool repeat_over{};     // signed source-over over repeat_texture
        bool repeat_roster{};   // repeat_over with the full RGB mask
        bool covered_repeat{};  // ordered coverage over repeat_texture
    };
    Routes routes;
    // Keep the source and sampled pass layouts resident when a fade crosses
    // a threshold. A changed proof within the same layout keeps its PSOs.
    struct Plans {
        std::array<WorldMaterialPlan,2> variants;
        unsigned current{};
    };
    Plans visual_plans;
    std::unique_ptr<Plans> physical_plans;
    Plans &plans(bool physical) {
        if (!physical)return visual_plans;
        if (!physical_plans) {
            physical_plans=std::make_unique<Plans>();
            if (!authored.pose_dependent())
                physical_plans->variants[0].material=pc_material::compile(authored);
        }
        return *physical_plans;
    }
};
// Immutable descriptors share an append-only storage page. An indirect
// candidate selects its own descriptor; equivalent raster state does not
// require a new bucket just because source sampling/coverage data differ.
// Instances retain the page independently of this bounded weak index.
using WorldMaterialWords=std::array<std::uint32_t,kHwSetup>;
using WorldMaterialIndex=WeakSceneIndex<WorldMaterialWords,std::remove_pointer_t<At1VkBuffer>,std::uint32_t,1024>;
extern WorldMaterialIndex world_material_buffers;
extern NativeParameterArena<kHwSetup, At1VkBufferUsage_Storage, At1VkMemory_Upload, 1024> world_materials;
extern At1VkDevice world_material_device;
// Field and unlit model draws store object-specific charts in the billboard slot.
inline constexpr unsigned world_packed_chart_bit=512u,world_constant_model_alpha_bit=8192u;
inline constexpr unsigned world_model_axes_bit=1024u,world_model_identity_bit=2048u,world_billboard_axes_bit=4096u;
inline constexpr unsigned camera_world_chart_bit=1u,camera_billboard_chart_bit=2u,camera_alternate_axes_bit=4u;
inline constexpr auto &world_chart_identity=raster::identity_matrix;
struct WorldUniform {
    std::array<float,4> rect{};
    scene_source::Matrix model{},billboard{};
    std::array<float,4> xy_kind{},tint{},uv_transform{};
    std::array<float,3> parameters{};
    std::uint32_t source_count{};
    // Active planes, source corners, auxiliary vec4 offset (clipped polygon
    // or skin prefix), and the immutable geometry's local word offset.
    // Unmodeled billboards can use the third word for constant RGBA.
    std::array<std::uint32_t,4> floor_info{};
    bool operator==(const WorldUniform &other) const {return !std::memcmp(this,&other,sizeof(*this));}
};
static_assert(sizeof(WorldUniform)==kWorldUniformBytes);
extern NativeParameterArena<sizeof(WorldUniform) / sizeof(std::uint32_t), At1VkBufferUsage_Uniform | At1VkBufferUsage_Storage> world_parameters;
using raster::RigidTriangleChart;

struct WorldCameraUniform {
    scene_source::Matrix view{},projection{};
    bool operator==(const WorldCameraUniform &other) const {return !std::memcmp(this,&other,sizeof(*this));}
};
static_assert(sizeof(WorldCameraUniform)==128);
struct WorldDrawParameters : WorldUniform {
    WorldCameraUniform particle_camera;
    std::array<scene_source::Vector,scene_source::floor_clip_capacity> floor_planes{};
    bool operator==(const WorldDrawParameters &other) const {
        return WorldUniform::operator==(other) && particle_camera==other.particle_camera &&
            !std::memcmp(floor_planes.data(),other.floor_planes.data(),floor_info[0]*sizeof(floor_planes[0]));
    }
};
// Shared by every object that samples this numeric camera and basis. Keep
// the raw 128-byte camera in pose comparisons and particle preparation.
struct WorldRasterCameraUniform {
    WorldCameraUniform source;
    scene_source::Matrix identity_chart{};
    scene_source::Basis projected_axes{};
    std::array<std::uint32_t,4> flags{};
};
static_assert(sizeof(WorldRasterCameraUniform)==kWorldCameraUniformBytes);
static_assert(offsetof(WorldRasterCameraUniform,identity_chart)==128 &&
              offsetof(WorldRasterCameraUniform,projected_axes)==192 &&
              offsetof(WorldRasterCameraUniform,flags)==240);
extern NativeParameterArena<sizeof(WorldRasterCameraUniform) / sizeof(std::uint32_t), At1VkBufferUsage_Uniform | At1VkBufferUsage_Storage> world_cameras;
struct WorldCameraLease {
    WorldCameraUniform state;
    NativeBufferSlice slice;
    std::shared_ptr<std::remove_pointer_t<At1VkDescriptorSet>> group;
    scene_source::Basis axes{};
    unsigned chart_flags{};
    bool share_charts{},alternate_axes{};
};
extern SceneBindingRing<WorldCameraLease,8> world_camera_leases;
struct WorldModelUniform {
    std::array<std::uint32_t,4> info{};
    scene_source::Matrix camera{},normal{};
    scene_source::Vector eye{},fog{},clip{},color{};
    std::array<scene_source::Vector,4> coefficients{};
    scene_source::Basis lights{};
    std::array<scene_source::Vector,4> light_color{};
    std::array<scene_source::Matrix,4> blend{};
    bool reads_uv_buffer() const { return (info[3]&0x80000000u)!=0; }
    bool operator==(const WorldModelUniform &other) const {return !std::memcmp(this,&other,sizeof(*this));}
};
static_assert(sizeof(WorldModelUniform)==640);
scene_source::Matrix model_camera_product(const scene_source::Camera &camera) noexcept;
// Several instances can sample one numerical camera chart. Keep the
// accumulation rule in the key: native and authored P*V can differ by ulps.
struct SampledModelCamera {
    scene_source::Matrix view{},projection{},product{};
    bool valid{},map{};
    const scene_source::Matrix &get(const scene_source::Camera &camera) {
        const auto use_map=scene_camera::map_model(camera);
        if(!valid || map!=use_map || std::memcmp(&camera.view,&view,sizeof(view)) ||
           std::memcmp(&camera.projection,&projection,sizeof(projection))) {
            view=camera.view;projection=camera.projection;
            product=model_camera_product(camera);
            map=use_map;valid=true;
        }
        return product;
    }
};

extern NativeParameterArena<sizeof(WorldModelUniform) / sizeof(std::uint32_t), At1VkBufferUsage_Uniform> world_models;
inline constexpr unsigned floor_polygon_capacity=scene_source::floor_corner_capacity+scene_source::floor_clip_capacity;
struct FloorCorner {
    scene_source::Vector position,stq;
};
using FloorPolygon=std::array<FloorCorner,floor_polygon_capacity>;
static_assert(sizeof(FloorCorner)==32);
inline constexpr auto floor_polygon_words=sizeof(FloorPolygon)/sizeof(std::uint32_t);
using FloorPolygonWords=std::array<std::uint32_t,floor_polygon_words>;
extern NativeParameterArena<floor_polygon_words, At1VkBufferUsage_Storage> world_floor_polygons;
extern SceneBuffer world_identity_roster;
// Only the operation words are immutable CPU data. UV values can be
// produced by compute and must not be overwritten by a deferred upload.
extern NativeParameterArena<4, At1VkBufferUsage_Uniform> world_uv_operations;
extern NativeParameterArena<4, At1VkBufferUsage_Storage | At1VkBufferUsage_TransferSrc> world_uv_constants;
inline void flush_world_parameters() {
    world_materials.flush();
    world_parameters.flush();world_models.flush();world_cameras.flush();world_floor_polygons.flush();
    world_uv_operations.flush();world_uv_constants.flush();
}
extern std::array<NativeParameterArena<4, At1VkBufferUsage_Storage | At1VkBufferUsage_TransferSrc, At1VkMemory_Device>, 2> world_uv_values;
struct WorldParameters {
    NativeBufferSlice slice;
    SceneBuffer owner;
    explicit operator bool() const {return bool(owner);}
};
// Source publications share immutable numerical coefficients. The graphics
// owner adds a GPU slice only when a raster consumer selects these exact
// bytes; sampled palettes and encoder-local UV values never enter this lease.
struct WorldProgram {
    const WorldModelUniform state;
    // A model's parts share the full coefficient block and its image key.
    const std::uint64_t content=XXH3_64bits(&state,sizeof(state));
    mutable WorldParameters uniform;
    explicit WorldProgram(WorldModelUniform value) : state(std::move(value)) {}
};
struct WorldFloorClip {
    scene_source::Matrix model;
    std::array<scene_source::Vector,scene_source::floor_clip_capacity> planes;
    unsigned plane_count{},count{};
    WorldParameters polygon;
    WorldUniform raster_state{};
    WorldParameters raster_uniform;

    bool matches(const WorldDrawParameters &state) const {
        return plane_count==state.floor_info[0] &&
            !std::memcmp(&model,&state.model,sizeof(model)) &&
            !std::memcmp(planes.data(),state.floor_planes.data(),plane_count*sizeof(planes[0]));
    }
};
// Only source-visible resident UV leases need deferred destruction.
// A transient sampled encoder value stays entirely on graphics.
extern GraphicsReleaseQueue world_uv_releases;
struct WorldUvNumber {
    unsigned arena{};
    WorldParameters value;
};
struct WorldUvResident final : scene_source::WorldUvLease {
    At1VkDevice device{};
    unsigned arena{};
    WorldParameters value;
    std::shared_ptr<const WorldUvNumber> number;
    std::shared_ptr<const scene_source::WorldUvExpression> sampled_source;
};
extern std::map<std::array<std::uint32_t, 2>, std::weak_ptr<const WorldUvNumber>> world_uv_literals;
extern std::array<std::uint32_t, 2> world_uv_literal_cursor;
extern std::shared_ptr<const WorldProgram> field_model_parameters;
struct WorldPreparedNative;
struct WorldPanoramaSample {
    scene_source::Matrix view,projection;
    std::optional<WorldUniform> panel;
};
struct WorldDrawPreparation {
    // Publication inputs of a pooled instance. Each group resets its readers;
    // an unchanged publication keeps the whole preparation.
    enum Change : unsigned {
        native_inputs=1u,   // scissor, room visibility, target extent: prepared paint
        material_inputs=2u, // material, images, sampled surface, model: and opacity proof
        pose_inputs=4u,     // source pose, motion, geometry, chart: every pose-bound field
        all_inputs=native_inputs|material_inputs|pose_inputs,
    };
    WorldDrawParameters state;
    WorldParameters uniform;
    std::optional<scene_source::Matrix> uploaded_chart;
    std::unique_ptr<WorldPanoramaSample> panorama;
    float uploaded_edge{};
    std::optional<pc_material::Proof> source_pc_proof;
    std::shared_ptr<WorldPreparedNative> prepared_native;
    std::optional<bool> held_local;
    bool pending_source_pose{true};
    bool has_readers() const noexcept {
        return !pending_source_pose || uniform || held_local || panorama || source_pc_proof || prepared_native;
    }
    void republish(unsigned changes=all_inputs);
};
struct WorldDrawPreparations {
    WorldDrawPreparation visual;
    std::unique_ptr<WorldDrawPreparation> physical;
    // An authored copy may replace its texture, chart or scissor.
    WorldDrawPreparations()=default;
    WorldDrawPreparations(const WorldDrawPreparations &) {}
    WorldDrawPreparations &operator=(const WorldDrawPreparations &) {
        visual={};physical.reset();return *this;
    }
};
// Borrow the selected author's coefficients and the numeric observation.
// Geometry/material/target remain in WorldInstance; a sample cannot replace
// those owners by copying a draw and then restoring selected source fields.
struct SampledWorld {
    const scene_source::WorldDraw &author;
    const scene_source::WorldPose &pose;
    const scene_source::Camera &camera;
    const scene_source::WorldModelState *program;
    const scene_source::Matrix *normal{};
    const scene_source::SkinPalette *skin{};
    bool camera_driven{};
    SampledWorld(const scene_source::WorldDraw &source,const scene_source::WorldPose &value,
                 const scene_source::Camera &view,const scene_source::WorldSample *evaluated=nullptr,
                 const scene_source::WorldMotion *placement=nullptr)
        :author(source),pose(value),camera(view),program(source.program.get()),
         normal(evaluated && evaluated->normal ? &*evaluated->normal : nullptr),
         skin(evaluated ? evaluated->skin.get() : nullptr),
         camera_driven(source.visual || source.visual_updates ||
            (placement ? placement->placement_visual : source.placement_visual) ||
            (placement ? placement->placement_updates : source.placement_updates)) {}
    scene_source::WorldModelSample model() const noexcept {
        scene_source::WorldModelSample result;
        result.program=program;result.camera=camera_driven ? &camera : nullptr;
        result.normal=normal;result.skin=skin;
        return result;
    }
};
struct WorldInstance {
    SceneWorldDraw source;
#ifdef _WIN32
    std::uint64_t player_qa_source{};
#endif
    std::shared_ptr<const WorldMesh> mesh;
    std::shared_ptr<const WorldSkinPrefix> skin_prefix;
    std::shared_ptr<WorldMaterial> material;
    // The paint owns exact sampled color; the cached material owns only its chart.
    SceneColorRead sampled_surface;
    std::shared_ptr<DecodedTexture> texture;
    const std::shared_ptr<DecodedTexture> &sampled_texture() const {
        return texture ? texture : material->texture;
    }
    // Proofs, recording and retained receipts must name the same image.
    const std::shared_ptr<DecodedTexture> &resolved_texture() const {
        return material->replacement ? material->replacement->texture : sampled_texture();
    }
    bool resident_material() const {
        return !sampled_surface && sampled_texture()==material->texture;
    }
    std::array<std::uint32_t,4> scissor{};
    std::shared_ptr<const WorldProgram> program;
    const WorldModelUniform &program_state() const {
        static const WorldModelUniform empty;
        return program ? program->state : empty;
    }
    mutable WorldDrawPreparations preparations;
    WorldDrawPreparation &preparation(bool physical) const {
        if (!physical)return preparations.visual;
        if (!preparations.physical)preparations.physical=std::make_unique<WorldDrawPreparation>();
        return *preparations.physical;
    }
};
void reset_world_preparation(WorldInstance &);

} // namespace live
} // namespace ps2::renderer::gpu::hw
