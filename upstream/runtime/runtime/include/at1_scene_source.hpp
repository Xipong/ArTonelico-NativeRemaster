#ifndef PS2_AT1_SCENE_SOURCE_HPP
#define PS2_AT1_SCENE_SOURCE_HPP
// Source geometry and camera values owned by the existing scene transport.
// Every matrix is column-major in the game's world/camera/GS units. These
// fields never contain pointers or positions reconstructed from screen XY.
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

namespace ps2::scene_source {
using Vector = std::array<float,4>;
using Matrix = std::array<Vector,4>;
using Basis = std::array<Vector,3>;

// Published by the EE after the source's ordered world work. Presentation may
// choose, repeat, or retire images of this source without changing its time.
struct Frame {
    std::uint32_t token{};
    std::uint32_t epoch{};
    std::int64_t time_ns{-1};
};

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
    bool operator==(const Camera &) const = default;
};

// Internal receipt from a completely pinned source scope, before any cull.
// A nonzero PC or matching count is only structural data, not authentication.
// Only that scope's native issuer may attach this to a sealed scene. The
// partial 1B248C actor/Qmap wrapper is not a complete field-scene issuer.
struct CameraCoverage {
    std::uint64_t camera_identity{}, camera_generation{}, camera_sample{};
    std::uint64_t candidate_epoch{}, scope_serial{};
    std::uint32_t scope_entry{}, scope_return{};
    std::uint32_t candidates{}, retained{}, rejected{}, unsupported{};
};
inline bool coverage_consistent(const CameraCoverage &r,const Camera &c) noexcept {
    return r.camera_identity==c.identity && r.camera_generation==c.generation &&
        r.camera_sample==c.sample && c.identity && c.generation && c.sample &&
        r.candidate_epoch && r.scope_serial && r.scope_entry && r.scope_return &&
        r.candidates && r.candidates==r.retained && !r.rejected && !r.unsupported;
}

struct Qmap {
    std::uint32_t version{};    // zero: absent; one: an authored billboard
    std::uint32_t kind{};
    Matrix local{};            // four local XYZW corners before any projection
    Vector anchor{};           // original placement slot +16, in world units
    Basis billboard{};         // context +336 first three camera-local columns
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
inline bool valid(const Qmap &q) noexcept {
    if(!q.version)return true;
    const auto &c=q.camera;
    return q.version==qmap_version && (q.kind==qmap_quad || q.kind==actor_strip || q.kind==qmap_rectangle) &&
           c.identity && c.generation && c.sample &&
           finite(q.local) && finite(q.anchor) && finite(q.billboard) &&
           finite(c.view) && finite(c.projection) && finite(c.axes) && finite(c.eye) && finite(c.bias_zoom);
}

// A resource owns local vertices independently of camera publications and
// source frames. Draws share this immutable allocation; only an actual source
// mutation produces a new revision. The render owner keeps the corresponding
// GPU buffer for the same lifetime, including interpolated presentations.
enum class WorldTopology : std::uint32_t { points=0, lines=1, line_strip=2, triangles=3, strip=4, fan=5, rectangle=6 };
enum class WorldSpace : std::uint32_t { billboard, world, particle };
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
    float normal_residual{1.f};
    Vector normal_prefix{};
    bool operator==(const WorldVertex &) const = default;
};
struct WorldGeometry {
    std::uint64_t revision{};
    std::uint64_t variant{}; // preparation inputs, independent of source-byte revision
    std::uint32_t count{};
    WorldTopology topology{};
    std::vector<WorldVertex> vertices=std::vector<WorldVertex>(world_vertex_capacity);
    std::array<Vector,2> guard_previous{}; // most recent first, across authored descriptor boundaries
    std::uint32_t guard_count{};
};
struct WorldMeshResource {
    std::uint64_t resource{},lifetime{};
    std::shared_ptr<const WorldGeometry> geometry;
};
struct WorldMaterialRegister {
    std::uint32_t reg{};
    std::uint64_t value{};
    bool operator==(const WorldMaterialRegister &) const = default;
};
// Authored image owner, independent of its current GS upload destination.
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
struct WorldMaterial {
    std::uint64_t revision{};
    std::vector<WorldMaterialRegister> registers;
    ImageSource image_source{};
    PaletteSource palette_source{};
    std::array<ImageSource,6> mip_sources{};
};
// Original HiP programs expressed as native vertex parameters. All values
// come from source matrices, light owners and material coefficients; no VU
// memory, instructions or command buffers cross the scene boundary.
struct WorldUvValue;
struct WorldModelState {
    std::uint32_t program{};
    Matrix camera{}; // exact authored P*V for source endpoint grouping
    Matrix normal{};
    Vector eye{},fog{},clip{},color{};
    std::array<Vector,4> coefficients{};
    Basis lights{};
    std::array<Vector,4> light_color{};
    std::array<Matrix,4> blend{};
    std::shared_ptr<WorldUvValue> uv;
    bool operator==(const WorldModelState &) const = default;
};
// UV animation may consume a value produced by an earlier native model.
// Keep its authored operands until the render owner resolves that one value;
// the resulting immutable lease replaces those operands and bounds history.
// Neither the expression nor its lease exposes a graphics instruction stream.
struct WorldUvExpression {
    enum class Kind : std::uint32_t { constant, stq, color, position, anchor };
    Kind kind{};
    bool interpolate_literal{};
    std::uint64_t frame{},lifetime{},instance{},resource{};
    std::array<std::uint32_t,2> literal{};
    std::shared_ptr<const WorldGeometry> geometry;
    std::uint32_t vertex{};
    Matrix model{};
    Camera camera{};
    std::shared_ptr<const WorldModelState> program;
};
struct WorldUvLease {
    virtual ~WorldUvLease()=default;
};
struct WorldUvValue {
    std::uint64_t frame{};
    mutable std::mutex mutex;
    mutable std::shared_ptr<const WorldUvExpression> source;
    mutable std::shared_ptr<const WorldUvLease> resident;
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
// Material registers inherited by an ordered source primitive's successor.
// The completed primitive owns no assembler vertices; no XYZ state crosses
// this seam. Each bit names a source-authored value, never a decoded packet.
enum MaterialField : std::uint32_t {
    material_prim=1u, material_tex0=2u, material_rgbaq=4u,
    material_uv=8u, material_st=16u, material_fog=32u,
    material_prmode=64u, material_prmodecont=128u, material_test=256u,
};
struct MaterialTail {
    std::uint32_t mask{},prim{};
    std::uint64_t tex0{},rgbaq{},uv{},st{};
    std::uint32_t fog{};
    std::uint32_t prmode{},prmodecont{};
    std::uint64_t test{};
    ImageSource image_source{};
    PaletteSource palette_source{};
};

inline constexpr unsigned floor_clip_capacity=8;
inline constexpr unsigned floor_corner_capacity=10;
struct WorldDraw {
    std::uint64_t resource{}, instance{}, lifetime{}, frame{};
    std::shared_ptr<const WorldGeometry> geometry;
    std::shared_ptr<const WorldMaterial> material;
    std::shared_ptr<const WorldModelState> program;
    bool material_only{};
    Qmap source{}; // authored camera and billboard pose; never a projected quad
    Matrix model{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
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
    WorldParticleState particle{};
    std::uint32_t tint{0x80808080u}; // RGBA /128; fades update instance state only
    float fog{255.f};
    Vector uv_transform{1,1,0,0}; // local UV scale XY and offset ZW
    bool extend_left{}; // authored panorama coverage policy, evaluated by the GPU
    // Inward source-space half-planes, after the floor's model transform.
    std::array<Vector,floor_clip_capacity> floor_planes{};
    unsigned floor_plane_count{};
};
inline bool valid_lease(const WorldGeometry &geometry) noexcept {
    if(!geometry.revision || !geometry.count || geometry.count>geometry.vertices.size() ||
       geometry.count>(1u<<20) || geometry.guard_count>2)return false;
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
inline bool valid(const WorldGeometry &geometry) noexcept {
    if(!valid_lease(geometry))return false;
    for(unsigned i=0;i<geometry.guard_count;++i)if(!finite(geometry.guard_previous[i]))return false;
    for(unsigned i=0;i<geometry.count;++i) {
        const auto &vertex=geometry.vertices[i];
        if(!finite(vertex.local) || !std::isfinite(vertex.uv[0]) ||
           !std::isfinite(vertex.uv[1]) || !std::isfinite(vertex.q) || !std::isfinite(vertex.uv_w) || !finite(vertex.normal) ||
           !finite(vertex.extra) || !std::isfinite(vertex.fog) || vertex.fog<0 || vertex.fog>255)return false;
    }
    return true;
}
inline bool valid(const WorldDraw &draw) noexcept {
    if(draw.material_only)
        return draw.resource && draw.instance && draw.lifetime && draw.material && !draw.geometry && !draw.program && !draw.tex0;
    if (draw.floor_plane_count>draw.floor_planes.size() ||
        (draw.floor_plane_count && (!draw.geometry || draw.geometry->topology!=WorldTopology::fan ||
         draw.geometry->count>floor_corner_capacity || draw.space!=WorldSpace::world))) return false;
    for (unsigned i=0;i<draw.floor_plane_count;++i) if (!finite(draw.floor_planes[i])) return false;
    return draw.resource && draw.instance && draw.lifetime && draw.geometry && valid_lease(*draw.geometry) &&
        draw.source.version && valid(draw.source) && finite(draw.model) && finite(draw.uv_transform) &&
        std::isfinite(draw.fog) && draw.fog>=0 && draw.fog<=255 &&
        (draw.space==WorldSpace::billboard || draw.space==WorldSpace::world ||
         (draw.space==WorldSpace::particle && finite(draw.particle.extent_rotation) &&
          finite(draw.particle.translation) && finite(draw.particle.camera_transform)));
}
static_assert(sizeof(Camera)==232 && sizeof(Qmap)==368);
static_assert(sizeof(CameraCoverage)==64 && std::is_trivially_copyable_v<CameraCoverage>);
static_assert(std::is_trivially_copyable_v<Qmap> && std::is_standard_layout_v<Qmap>);
} // namespace ps2::scene_source

#endif
