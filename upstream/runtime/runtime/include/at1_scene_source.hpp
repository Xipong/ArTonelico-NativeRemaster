#ifndef PS2_AT1_SCENE_SOURCE_HPP
#define PS2_AT1_SCENE_SOURCE_HPP
// Source geometry and camera values owned by the existing scene transport.
// Every matrix is column-major in the game's world/camera/GS units. These
// fields never contain pointers or positions reconstructed from screen XY.
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cmath>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>
#include <type_traits>
#include "ps2/ram_address.hpp"
#include "at1_world_vertex_view.hpp"
#include "at1_independent_uv.hpp"

namespace ps2::scene_source {
using Vector = std::array<float,4>;
using Matrix = std::array<Vector,4>;
using Basis = std::array<Vector,3>;

// Every visual owner uses the EE clock. A presentation deadline is never an
// animation timestamp; the host maps its paced clock onto this time domain.
struct VisualTime {
    std::uint64_t epoch{};
    std::int64_t time_ns{-1};
    bool operator==(const VisualTime &) const = default;
};
// VisualClock supports at most two EE periods behind the current publication
// (one normal delay plus one early-anchor period). Owners retain discrete
// events over that window and its predecessor. In-flight publications keep
// their immutable event data independently of later source compaction.
inline constexpr std::int64_t nominal_tick_ns=16'666'667;
inline constexpr std::int64_t visual_history_ns=2*nominal_tick_ns;
// Written and read only by the EE owner. Immutable publications carry a copy
// to the renderer; restoring the guest starts a new presentation epoch.
inline std::uint64_t visual_epoch{1};
inline std::int64_t source_time_ns(std::uint64_t cycles,std::uint64_t cycles_per_second) noexcept {
    constexpr std::uint64_t second=1'000'000'000;
    if(!cycles_per_second || cycles_per_second>UINT64_MAX/second)return -1;
    const auto fraction=(cycles%cycles_per_second)*second/cycles_per_second;
    const auto seconds=cycles/cycles_per_second;
    return seconds>(INT64_MAX-fraction)/second ? -1 : std::int64_t(seconds*second+fraction);
}

// Published by the EE after the source's ordered world work. Presentation may
// choose, repeat, or retire images of this source without changing its time.
struct Frame {
    std::uint32_t token{};
    std::uint32_t epoch{};
    std::int64_t time_ns{-1};
    std::int64_t host_time_ns{};
    std::int64_t period_ns{16'666'667};
};

// Authored clips and hierarchies own evaluation. A render sample cannot read
// mutable guest RAM or advance the gameplay animation cursor.
class WorldAnimation {
public:
    class Reader {
    public:
        virtual ~Reader()=default;
        virtual bool sample(std::int64_t game_time_ns,unsigned joint,Matrix &world,Matrix &normal)=0;
    };
    virtual ~WorldAnimation()=default;
    // Publications with reusable hierarchy scratch give each scene reader
    // a private evaluator that borrows this publication for its lifetime.
    // Stateless animations need no additional storage.
    virtual std::unique_ptr<Reader> make_reader() const {return {};}
    // Dynamic owner bindings resolve once at the render-operation boundary.
    // An empty lease means this provider is already immutable; its caller's
    // existing shared ownership keeps it alive for all joint samples.
    virtual std::shared_ptr<const WorldAnimation> lease_at(std::int64_t) const { return {}; }
    // A dynamic binding can replace an exact joint at the very same time.
    // Use the already pinned publication and its author's matrix arithmetic.
    // False preserves the palette supplied by the draw.
    virtual bool refresh_skin_anchor(const WorldAnimation &,std::int64_t,unsigned,
                                     const Matrix &,Matrix &) const {return false;}
    virtual bool sample(std::int64_t game_time_ns,unsigned joint,Matrix &world,Matrix &normal) const=0;
};
struct WorldAnimationBinding {
    std::shared_ptr<const WorldAnimation> animation;
    unsigned joint{};
    Matrix inverse_bind{};
    VisualTime time{};
    bool operator==(const WorldAnimationBinding &) const = default;
};
struct VisualWorldState;
class VisualWorldChannel;

struct Camera {
    std::uint64_t identity{};   // high32: render context (+960 picking); low32: source camera
    std::uint64_t generation{}; // reset, context rebinding or authored cut
    std::uint64_t sample{};     // one completed source camera publication
    Matrix view{};             // render context +80, world -> camera
    Matrix projection{};       // render context +144, camera -> GS homogeneous
    // Authored right-handed camera-world columns: normalize(up x forward),
    // normalize(forward) x right, normalize(forward), each with W=0. The
    // camera looks along +Z. 341D88 transposes these columns and forms
    // -R^T*eye; the field builder then adds bias X/Y to view translation.
    Basis axes{};
    // Exact fourth source-matrix column, including the original EE add of
    // position + offset after shake. Source rounding/grouping is preserved
    // in view and projection; they are the endpoint equivalence oracle.
    Vector eye{};
    Vector bias_zoom{};        // camera-space X/Y bias, source zoom, reserved zero
    VisualTime time{};
    bool operator==(const Camera &) const = default;
};

struct Qmap {
    std::uint32_t version{};    // zero: absent; one: an authored billboard
    std::uint32_t kind{};
    Matrix local{};            // four local XYZW corners before any projection
    Camera camera{};
    bool operator==(const Qmap &) const = default;
};
inline constexpr std::uint32_t qmap_version=1;
inline constexpr std::uint64_t field_qmap_resource=0x51ull<<56;
inline constexpr std::uint32_t qmap_quad=1, actor_strip=2, qmap_rectangle=3;
inline bool finite(const Vector &v) noexcept {
    for(const auto f:v) if(!std::isfinite(f))return false;
    return true;
}
template<std::size_t N>
inline bool finite(const std::array<Vector,N> &m) noexcept {
    for(const auto &v:m) if(!finite(v))return false;
    return true;
}
inline bool valid(const Camera &camera) noexcept {
    return camera.identity && camera.generation && camera.sample &&
        finite(camera.view) && finite(camera.projection) && finite(camera.axes) &&
        finite(camera.eye) && finite(camera.bias_zoom);
}
inline bool valid(const Qmap &q,const Camera *sample=nullptr) noexcept {
    if(!q.version)return true;
    const auto &c=sample ? *sample : q.camera;
    return q.version==qmap_version && (q.kind==qmap_quad || q.kind==actor_strip || q.kind==qmap_rectangle) &&
           finite(q.local) && valid(c);
}

// A resource owns local vertices independently of camera publications and
// source frames. Draws share this immutable allocation; only an actual source
// mutation produces a new revision. The render owner keeps the corresponding
// GPU buffer for the same lifetime, including interpolated presentations.
enum class WorldTopology : std::uint32_t { points=0, lines=1, line_strip=2, triangles=3, strip=4, fan=5, rectangle=6 };
enum class WorldSpace : std::uint32_t { billboard, world, particle };
enum class PanoramaEdge : std::uint8_t { none, left, right };
inline constexpr unsigned world_vertex_capacity=16;
// Source memory already has a single write-notification boundary. Native
// resources subscribe there so unchanged geometry is neither decoded nor
// copied on a camera update. This callback belongs to the emulation owner.
using WorldWriteObserver=void (*)(std::uint32_t,unsigned);
inline std::atomic<WorldWriteObserver> world_write_observer{};
inline std::atomic<std::uint64_t> world_epoch{1};
inline constexpr unsigned world_ram_bytes=ram_address::kSize;
inline constexpr unsigned world_page_shift=12,world_page_count=world_ram_bytes>>world_page_shift;
struct WorldVertex {
    Vector local{};
    std::array<float,2> uv{}; // texels for fixed UV, normalized ST otherwise
    std::uint32_t rgba{};
    float fog{255.f};
    float q{1.f};
    float uv_w{};
    Vector normal{};
    Vector extra{};
    bool operator==(const WorldVertex &) const = default;
};
inline bool valid_vertex(const WorldVertex &vertex) noexcept {
    return finite(vertex.local) && std::isfinite(vertex.uv[0]) && std::isfinite(vertex.uv[1]) &&
        std::isfinite(vertex.q) && std::isfinite(vertex.uv_w) && finite(vertex.normal) &&
        finite(vertex.extra) && std::isfinite(vertex.fog) && vertex.fog>=0 && vertex.fog<=255;
}
struct WorldGeometry {
    using VertexView=WorldVertexView<WorldVertex>;
    std::uint64_t revision{};
    std::uint64_t variant{}; // preparation inputs, independent of source-byte revision
    std::uint32_t count{};
    WorldTopology topology{};
    // Ordinary geometry owns its local rows. HiP groups instead share the
    // immutable authored table, including their full non-raster source tail.
    std::vector<WorldVertex> vertices=std::vector<WorldVertex>(world_vertex_capacity);
    std::shared_ptr<const VertexView> vertex_view;
    bool source_vertices_valid{}; // set only by the immutable HiP importer
    WorldGeometry()=default;
    explicit WorldGeometry(std::shared_ptr<const VertexView> view):vertices{},vertex_view(std::move(view)) {}
    std::size_t vertex_extent() const noexcept {return vertex_view ? vertex_view->size() : vertices.size();}
    WorldVertex vertex(unsigned i) const {return vertex_view ? vertex_view->vertex(i) : vertices[i];}
    bool same_vertices(const WorldGeometry &other,bool resolve=true) const {
        if(count!=other.count)return false;
        if(vertex_view && other.vertex_view && vertex_view->identical(*other.vertex_view))return true;
        if(!resolve && ((vertex_view && !vertex_view->ready()) || (other.vertex_view && !other.vertex_view->ready())))return false;
        if(!vertex_view && !other.vertex_view)
            return !count || !std::memcmp(vertices.data(),other.vertices.data(),count*sizeof(WorldVertex));
        // A dirty descriptor can leave most of its windows unchanged. Compare
        // only those windows whose source identity no longer proves equality.
        for(unsigned i=0;i<count;++i) {
            const auto a=vertex(i),b=other.vertex(i);
            if(std::memcmp(&a,&b,sizeof(WorldVertex)))return false;
        }
        return true;
    }
    std::array<Vector,2> guard_previous{}; // most recent first, across authored descriptor boundaries
    struct GuardRef {
        std::shared_ptr<const VertexView> view;
        unsigned index{};
    };
    std::array<GuardRef,2> guard_sources{};
    std::uint32_t guard_count{};
    Vector guard_position(unsigned i) const {
        const auto &ref=guard_sources[i];
        return ref.view ? ref.view->vertex(ref.index).local : guard_previous[i];
    }
    std::array<Vector,2> guard_positions() const {return {guard_position(0),guard_position(1)};}
    bool same_guards(const WorldGeometry &other,bool resolve=true) const {
        if(guard_count!=other.guard_count)return false;
        for(unsigned i=0;i<guard_count;++i) {
            const auto &a=guard_sources[i],&b=other.guard_sources[i];
            if(a.view && b.view && a.index==b.index && a.view->identical(*b.view))continue;
            if(!resolve && ((a.view && !a.view->ready()) || (b.view && !b.view->ready())))return false;
            const auto x=guard_position(i),y=other.guard_position(i);
            if(std::memcmp(x.data(),y.data(),sizeof(Vector)))return false;
        }
        return true;
    }
    std::shared_ptr<const WorldNormalPrefixPlan> normal_plan;
    std::size_t normal_group{};
    std::span<const WorldNormalPrefix> normal_rows() const {
        return normal_plan ? normal_plan->resolve(normal_group).first(count) : std::span<const WorldNormalPrefix>{};
    }
    // Equal positions and appearance keep the base GPU allocation across
    // ordered revisions. Skin prefixes depend on the entire authored stream
    // and have their own binding.
    bool equivalent_ordered_vertices(const WorldGeometry &other) const {
        return vertex_view && other.vertex_view &&
           (vertex_view->deferred_order() || other.vertex_view->deferred_order()) &&
           topology==other.topology && same_guards(other) && same_vertices(other);
    }
};
struct WorldMeshResource {
    std::uint64_t resource{},lifetime{};
    std::shared_ptr<const WorldGeometry> geometry;
};
// Cold asset decoding resolves a fixed material value set. Queue consumers
// receive no command/register list and never replay source asset operations.
struct WorldMaterialContext {
    enum Field : std::uint32_t {
        texture=1u, clamp=2u, filter=4u, origin=8u, scissor=16u, blend=32u,
        test=64u, force_alpha=128u, color_policy=256u, depth_policy=512u,
        first_mips=1024u, second_mips=2048u,
    };
    std::uint32_t fields{};
    // Texture words contain format/extent/sampling policy only. The mask
    // composes the source's full selection and palette-only edits at load.
    std::uint64_t texture_value{},texture_mask{};
    bool replaces_image{};
    std::uint64_t clamp_value{},filter_value{},origin_value{},scissor_value{},blend_value{},
        test_value{},force_alpha_value{},color_value{},depth_value{};
    bool selects_image() const noexcept {return (fields&texture) && replaces_image;}
    void overlay_texture(std::uint64_t value,std::uint64_t mask,bool replace) noexcept {
        const auto prior_mask=(fields&texture) ? texture_mask : 0;
        texture_value=(texture_value&prior_mask&~mask)|(value&mask);
        texture_mask=prior_mask|mask;
        replaces_image=selects_image() || replace;
        fields|=texture;
    }
    void overlay(const WorldMaterialContext &next) noexcept {
        if(next.fields&texture)overlay_texture(next.texture_value,next.texture_mask,next.replaces_image);
        if(next.fields&clamp)clamp_value=next.clamp_value;
        if(next.fields&filter)filter_value=next.filter_value;
        if(next.fields&origin)origin_value=next.origin_value;
        if(next.fields&scissor)scissor_value=next.scissor_value;
        if(next.fields&blend)blend_value=next.blend_value;
        if(next.fields&test)test_value=next.test_value;
        if(next.fields&force_alpha)force_alpha_value=next.force_alpha_value;
        if(next.fields&color_policy)color_value=next.color_value;
        if(next.fields&depth_policy)depth_value=next.depth_value;
        fields|=next.fields;
    }
};
struct WorldMaterialGlobals {
    enum Field : std::uint32_t {
        scan_mask=2u, texture_alpha=4u, fog_color=8u,
        dither_matrix=16u, dither=32u, color_clamp=64u, alpha_blend=128u,
    };
    std::uint32_t fields{};
    std::optional<bool> second_context;
    std::uint64_t scan_mask_value{},texture_alpha_value{},
        fog_color_value{},dither_matrix_value{},dither_value{},color_clamp_value{},alpha_blend_value{};
    void overlay(const WorldMaterialGlobals &next) noexcept {
        if(next.second_context.has_value())second_context=next.second_context;
        if(next.fields&scan_mask)scan_mask_value=next.scan_mask_value;
        if(next.fields&texture_alpha)texture_alpha_value=next.texture_alpha_value;
        if(next.fields&fog_color)fog_color_value=next.fog_color_value;
        if(next.fields&dither_matrix)dither_matrix_value=next.dither_matrix_value;
        if(next.fields&dither)dither_value=next.dither_value;
        if(next.fields&color_clamp)color_clamp_value=next.color_clamp_value;
        if(next.fields&alpha_blend)alpha_blend_value=next.alpha_blend_value;
        fields|=next.fields;
    }
};
struct WorldMaterialValues : WorldMaterialGlobals {
    std::array<WorldMaterialContext,2> contexts{};
    bool writes_contexts() const noexcept {return contexts[0].fields || contexts[1].fields;}
    bool empty() const noexcept {return !second_context.has_value() && !fields && !writes_contexts();}
    bool replaces_image() const noexcept {return contexts[0].selects_image() || contexts[1].selects_image();}
    void overlay(const WorldMaterialValues &next) noexcept {
        WorldMaterialGlobals::overlay(next);
        for(unsigned i=0;i<contexts.size();++i)contexts[i].overlay(next.contexts[i]);
    }
};
inline constexpr std::uint64_t material_texture_fields=~(0xfffffull|(0x3fffull<<37)|(7ull<<61));
// Authored image owner, independent of render-side texture placement.
// This handle selects the immutable upload revision at the ordered render
// boundary; it never certifies that a reused source allocation is unchanged.
// Zero means the source author has not supplied an image owner.
struct ImageSource {
    std::uint64_t object{};
    std::uint32_t part{},bank{};
    bool operator==(const ImageSource &) const = default;
    explicit operator bool() const { return object!=0; }
};
// A material selects both an uploaded palette asset and its source layout.
// Values are captured by its author before queueing; retained draws never
// consult a mutable CLUT slot or the source descriptor again.
struct PaletteSource {
    enum class Order : std::uint32_t { linear,index4,index8 };
    ImageSource image{};
    std::uint32_t first{},count{},row{},column{};
    Order order{Order::linear};
    bool operator==(const PaletteSource &) const = default;
    explicit operator bool() const { return bool(image); }
};
struct WorldMaterial;
struct WorldMaterialSource {
    virtual ~WorldMaterialSource()=default;
    virtual const WorldMaterial &read() const=0;
    // A deferred decoder can retain arbitrary immutable owners until consumed.
    virtual bool cacheable_placement() const noexcept {return false;}
};
struct WorldMaterial final : WorldMaterialSource {
    const WorldMaterial &read() const override {return *this;}
    bool cacheable_placement() const noexcept override {return !surface_lease;}
    std::uint64_t revision{};
    std::uint64_t surface_source{};
    std::shared_ptr<const void> surface_lease;
    WorldMaterialValues values;
    ImageSource image_source{};
    PaletteSource palette_source{};
    std::array<ImageSource,6> mip_sources{};
};
// Copying, comparing and validating a scene row only retain its publication.
// Material consumers dereference it at the ordered draw or exact observation.
class WorldMaterialLease {
    std::shared_ptr<const WorldMaterialSource> source_;
public:
    WorldMaterialLease()=default;
    template<class T> requires std::is_base_of_v<WorldMaterialSource,T>
    WorldMaterialLease(std::shared_ptr<T> source):source_(std::move(source)) {}
    const WorldMaterial *operator->() const {return &source_->read();}
    const WorldMaterial &operator*() const {return source_->read();}
    explicit operator bool() const noexcept {return bool(source_);}
    bool operator==(const WorldMaterialLease &) const=default;
    void reset() noexcept {source_.reset();}
    bool cacheable_placement() const noexcept {return !source_ || source_->cacheable_placement();}
};
// Original HiP programs expressed as native vertex parameters. All values
// come from source matrices, light owners and material coefficients; no VU
// memory, instructions or command buffers cross the scene boundary.
struct WorldUvValue;
using SkinPalette=std::array<Matrix,4>;
struct WorldSkin {
    SkinPalette matrices{};
    std::array<WorldAnimationBinding,4> joints{};
    bool animated() const noexcept {
        return std::ranges::any_of(joints,[](const auto &joint){return bool(joint.animation);});
    }
};
struct JointMatrices {Matrix world{},normal{};};
// One exact node of an immutable skeleton publication. Shape, Bank8 and
// lighting share it even if the next game update changes the hierarchy.
struct WorldJointPose {
    virtual ~WorldJointPose()=default;
    virtual const JointMatrices &matrices() const=0;
};
using WorldJointLease=std::shared_ptr<const WorldJointPose>;
struct WorldModelState {
    std::uint32_t program{};
    Matrix camera{}; // exact authored P*V for source endpoint grouping
    Matrix normal{};
    Vector eye{},fog{},clip{},color{};
    std::array<Vector,4> coefficients{};
    Basis lights{};
    std::array<Vector,4> light_color{};
    std::shared_ptr<const WorldSkin> skin;
    const SkinPalette &blend() const noexcept {
        static constexpr SkinPalette empty{};
        return skin ? skin->matrices : empty;
    }
    std::shared_ptr<WorldUvValue> uv;
    WorldJointLease joint;
    const Matrix &normal_matrix() const {return joint ? joint->matrices().normal : normal;}
    const Matrix &model_matrix(const Matrix &model) const {return joint ? joint->matrices().world : model;}
    bool operator==(const WorldModelState &) const = default;
};
// Coefficient ownership is independent of geometry, textures and draw order.
// A UV expression and a raster draw read the same animation contract without
// constructing a substitute draw merely to evaluate its model or camera.
struct WorldMotion {
    std::shared_ptr<const WorldModelState> program;
    std::uint8_t actor_opacity{128}; // HSE part opacity in /128 units
    // One immutable HSE local chart; the parent may move without replacing its cel.
    std::uint64_t actor_local_revision{};
    std::shared_ptr<const VisualWorldState> visual,placement_visual;
    std::shared_ptr<const WorldAnimation> animation;
    unsigned animation_joint{};
    std::shared_ptr<const VisualWorldChannel> visual_updates,placement_updates;
    bool has_visual_camera() const noexcept {
        return visual || placement_visual || visual_updates || placement_updates;
    }
};
// UV animation may consume a value produced by an earlier native model.
// Keep its authored operands until the render owner resolves that one value;
// the resulting immutable lease replaces those operands and bounds history.
// Neither the expression nor its lease exposes a graphics instruction stream.
class WorldUvAnimation {
public:
    virtual ~WorldUvAnimation()=default;
    virtual std::array<std::uint32_t,2> sample(std::int64_t game_time_ns) const=0;
};
struct WorldUvExpression : WorldMotion {
    virtual ~WorldUvExpression()=default;
    virtual std::array<std::uint32_t,2> literal_words() const {return literal;}
    enum class Kind : std::uint32_t { constant, stq, color, position, anchor };
    Kind kind{};
    bool interpolate_literal{};
    std::uint64_t frame{},lifetime{},instance{},resource{};
    std::array<std::uint32_t,2> literal{};
    std::shared_ptr<const WorldGeometry> geometry;
    std::uint32_t vertex{};
    Matrix model{};
    Camera camera{};
    std::shared_ptr<const WorldUvAnimation> literal_animation;
    const Matrix &model_matrix() const {return program ? program->model_matrix(model) : model;}
};
struct WorldUvLease {
    virtual ~WorldUvLease()=default;
};
struct WorldUvValue : IndependentUv<WorldUvExpression> {
    const std::uint64_t frame;
private:
    // Only the ordered graphics owner reads or writes a resident binding.
    // The EE only accesses the independent numeric/source receipt.
    std::shared_ptr<const WorldUvLease> resident_;
public:
    explicit WorldUvValue(std::shared_ptr<const WorldUvExpression> expression={},std::uint64_t frame=0)
        :IndependentUv(std::move(expression)),frame(frame) {}
    const std::shared_ptr<const WorldUvLease> &resident() const noexcept {return resident_;}
    void publish_resident(std::shared_ptr<const WorldUvLease> value) {
        if(!value || !endpoint() || resident_)throw std::logic_error("Invalid resident UV publication");
        resident_=std::move(value);
        retire_source();
    }
};
// Particle simulation owns one unprojected center. Its authored size is in
// homogeneous screen units, independent of camera focal length; the GPU
// divides the extents by clip W before applying the source rotation.
struct WorldParticleState {
    Vector extent_rotation{0,0,1,0}; // half X/Y, source cosine, signed sine
    Vector translation{0,0,0,1};    // emitter pool translation before model
    Matrix camera_transform{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
    bool operator==(const WorldParticleState &) const = default;
};
// Shared placement of an ordered field actor. Local part transforms,
// image selections and authored opacity belong to the immutable roster.
struct WorldActorPose {
    Vector anchor{};
    Basis billboard{};
    std::uint32_t rgba{};
    bool operator==(const WorldActorPose &) const = default;
};
// Camera-local room basis and the field's current appearance are shared by
// the visible interval. A placement keeps its own anchor and authored alpha.
class RoomVisibility;
struct RoomViewport {
    unsigned width{},height{};
    float x_scale{};
    bool operator==(const RoomViewport &) const = default;
};
struct WorldRoomView {
    Basis billboard{};
    std::uint32_t rgba{};
    bool authored_alpha{};
    float fog{255.f};
    std::shared_ptr<const RoomVisibility> visibility;
    unsigned member{}; // index in this immutable room segment
};
inline bool valid(const WorldActorPose &pose) noexcept {
    return finite(pose.anchor) && finite(pose.billboard);
}
inline constexpr unsigned floor_clip_capacity=8;
inline constexpr unsigned floor_corner_capacity=10;
// The numerical local state is shared by source publication, interpolation,
// material coverage and GPU recording. Resource/animation leases never become
// a sampled pose, and the camera keeps its independent publication identity.
struct WorldPose {
    Matrix model{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
    Vector anchor{}; // original placement in world units
    Basis billboard{}; // authored camera-local columns
    WorldParticleState particle{};
    Vector uv_transform{1,1,0,0};
    // Inward source-space half-planes, after the floor model transform.
    std::array<Vector,floor_clip_capacity> floor_planes{};
    std::uint32_t tint{0x80808080u};
    float fog{255.f};
    unsigned floor_plane_count{};
    bool operator==(const WorldPose &) const = default;
};
static_assert(sizeof(WorldPose)==64+16+48+96+16+floor_clip_capacity*16+12);
static_assert(std::is_trivially_copyable_v<WorldPose>);

// An evaluation owns only its numerical result and the sampled skin palette.
// Mesh, material, image and author-channel ownership remain with the source.
struct WorldSample : WorldPose {
    Camera camera;
    std::optional<Matrix> normal;
    std::shared_ptr<const SkinPalette> skin;
    WorldSample()=default;
    WorldSample(const WorldPose &pose,const Camera &view):WorldPose(pose),camera(view) {}
};
struct WorldModelSample {
    const WorldModelState *program{};
    const Camera *camera{};
    const Matrix *normal{};
    const SkinPalette *skin{};
    WorldModelSample()=default;
    WorldModelSample(const WorldMotion &motion,const Camera &view)
        :program(motion.program.get()),camera(motion.has_visual_camera() ? &view : nullptr) {}
    WorldModelSample(const WorldMotion &motion,const WorldSample &sample)
        :WorldModelSample(motion,sample.camera) {
        normal=sample.normal ? &*sample.normal : nullptr;skin=sample.skin.get();
    }
};
struct WorldDraw : WorldPose, WorldMotion {
    std::uint64_t resource{}, instance{}, lifetime{}, frame{};
    std::shared_ptr<const WorldGeometry> geometry;
    WorldMaterialLease material;
    bool material_only{};
    std::uint32_t actor_rgba{0x80808080u}; // unmodulated parent color for serialized HSE submissions
    Qmap source{}; // immutable local chart and the authored camera observation
    // Explicit source write before sampling. Models with a material record
    // inherit its TEX0/CLUT instead of supplying a separate write.
    std::optional<std::uint64_t> tex0;
    ImageSource image_source{};
    PaletteSource palette_source{};
    std::array<ImageSource,6> mip_sources{};
    // Atlas ownership follows the source material selected by this placement.
    std::optional<std::array<std::int32_t,4>> atlas_cell;
    std::uint32_t prim{};
    WorldSpace space{WorldSpace::billboard};
    PanoramaEdge panorama_edge{}; // source-authenticated panorama continuation
    // Explicit simulation membership event. An unset value means the owner
    // predates this observation, such as a world restored from a checkpoint.
    VisualTime birth_time{};
    void resolve_joint_model() {
        if(!program || !program->joint)return;
        model=program->joint->matrices().world;
        if(!finite(model))throw std::runtime_error("Nonfinite HiP model transform");
    }
};
inline void apply_actor_pose(WorldDraw &draw,const WorldActorPose &pose) noexcept {
    draw.anchor=pose.anchor;
    draw.billboard=pose.billboard;
    const auto alpha=((pose.rgba>>24)*draw.actor_opacity)/128u;
    draw.tint=(pose.rgba&0xffffffu)|(alpha<<24);
}

inline bool valid_lease(const WorldGeometry &geometry) noexcept {
    if(!geometry.revision || !geometry.count || geometry.count>geometry.vertex_extent() ||
       geometry.count>(1u<<20) || geometry.guard_count>2 ||
       (geometry.normal_plan && geometry.normal_plan->group_size(geometry.normal_group)<geometry.count))return false;
    switch(geometry.topology) {
    case WorldTopology::points: return true;
    case WorldTopology::lines: return geometry.count>=2 && geometry.count%2==0;
    case WorldTopology::line_strip: return geometry.count>=2;
    case WorldTopology::triangles: return geometry.count>=3 && geometry.count%3==0;
    case WorldTopology::strip: case WorldTopology::fan: return geometry.count>=3;
    case WorldTopology::rectangle: return geometry.count>=2 && geometry.count%2==0;
    default:return false;
    }
}
// Full vertex validation belongs to creation and dirty replacement only.
// Ordered frame publication validates the immutable lease without reading it.
inline bool valid(const WorldGeometry &geometry) {
    if(!valid_lease(geometry))return false;
    for(unsigned i=0;i<geometry.guard_count;++i) {
        const auto &ref=geometry.guard_sources[i];
        if(ref.view && ref.index>=ref.view->size())return false;
        if((!ref.view || !ref.view->validated()) && !finite(geometry.guard_position(i)))return false;
    }
    if(geometry.vertex_view && geometry.vertex_view->validated())return true;
    for(unsigned i=0;i<geometry.count;++i)if(!valid_vertex(geometry.vertex(i)))return false;
    return true;
}
inline bool valid(const WorldMeshResource &source) noexcept {
    return source.resource && source.lifetime && source.geometry && valid_lease(*source.geometry);
}
inline bool valid(const WorldDraw &draw,const Camera *sample=nullptr) noexcept {
    if(draw.material_only)
        return draw.resource && draw.instance && draw.lifetime && draw.material && !draw.geometry && !draw.program && !draw.tex0;
    if (draw.floor_plane_count>draw.floor_planes.size() ||
        (draw.floor_plane_count && (!draw.geometry || draw.geometry->topology!=WorldTopology::fan ||
         draw.geometry->count>floor_corner_capacity || draw.space!=WorldSpace::world))) return false;
    for (unsigned i=0;i<draw.floor_plane_count;++i) if (!finite(draw.floor_planes[i])) return false;
    return draw.resource && draw.instance && draw.lifetime && draw.geometry && valid_lease(*draw.geometry) &&
        draw.source.version && valid(draw.source,sample) && finite(draw.model) && finite(draw.anchor) &&
        finite(draw.billboard) && finite(draw.uv_transform) &&
        std::isfinite(draw.fog) && draw.fog>=0 && draw.fog<=255 &&
        (draw.space==WorldSpace::billboard || draw.space==WorldSpace::world ||
         (draw.space==WorldSpace::particle && finite(draw.particle.extent_rotation) &&
          finite(draw.particle.translation) && finite(draw.particle.camera_transform)));
}
static_assert(std::is_trivially_copyable_v<Qmap> && std::is_standard_layout_v<Qmap>);
} // namespace ps2::scene_source

#endif
