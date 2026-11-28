#pragma once
// Source geometry and camera values owned by the existing scene transport.
// Every matrix is column-major in the game's world/camera/GS units. These
// fields never contain pointers or positions reconstructed from screen XY.
#include <array>
#include <cstdint>
#include <cmath>
#include <type_traits>

namespace ps2::scene_source {
using Vector = std::array<float,4>;
using Matrix = std::array<Vector,4>;
using Basis = std::array<Vector,3>;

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
static_assert(sizeof(Camera)==232 && sizeof(Qmap)==368);
static_assert(sizeof(CameraCoverage)==64 && std::is_trivially_copyable_v<CameraCoverage>);
static_assert(std::is_trivially_copyable_v<Qmap> && std::is_standard_layout_v<Qmap>);
} // namespace ps2::scene_source
