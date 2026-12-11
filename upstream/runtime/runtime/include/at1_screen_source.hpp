#pragma once
#include "at1_scene_source.hpp"
#include "at1_hud_source.hpp"
#include "at1_native_ui.hpp"
#include "at1_native_capture.hpp"
#include <array>
#include <cstddef>
#include <type_traits>
#include <bitset>
#include <atomic>
#include <cstdint>
#include <optional>
#include <vector>

namespace at1::resources { struct SourceAsset; }
namespace ps2 { struct Cpu; namespace at1_authored_effect_ingress { struct Receipt; } }
namespace ps2::screen_source {
struct EffectGeometry;
// Completed source values, captured before the author would have written a
// transport envelope. Positions and fixed UVs retain the source's 12.4 units;
// texture resources have native identities independent of their source words.
struct Vertex {
    std::uint32_t x{},y{},z{},rgba{};
    std::uint32_t u{},v{};
    float s{},t{},q=1.f;
    std::uint8_t fog{};
    bool operator==(const Vertex &) const = default;
};
// An owned replacement for the sampled image of a rectangle or projected strip.
// Persistent source material registers remain those of the original draw.
struct ImagePaint {
    struct ProjectiveUv {
        float scale_s{},scale_t{},offset_s{},offset_t{};
    };
    ::at1::hud_source::TextureSource texture;
    std::array<unsigned,4> uv{}; // left, top, right, bottom in source 12.4 units
    // Authenticated expanded captions have their own bounds. The source
    // vertices retain their original coordinates, tint and depth.
    std::optional<std::array<unsigned,4>> bounds{};
    std::optional<ProjectiveUv> projective_uv{};
};
// The source widget selects its artwork and the exact authenticated original.
// Rendering may verify the immutable image/CLUT, but never infer a caption or
// consult a later language/catalog publication. The original sprite still owns
// geometry, tint, blend, alpha/depth tests and filtering.
struct CaptionPaint {
    std::shared_ptr<const ::at1::image::Data> image;
    std::shared_ptr<const ::at1::resources::SourceAsset> original;
    std::array<unsigned,4> rect{}; // original atlas x, y, width, height
};
struct Primitive {
    scene_source::WorldTopology topology=scene_source::WorldTopology::rectangle;
    unsigned context{};
    bool smooth{},textured{},fog{},blend{},antialias{},fixed_uv=true;
    std::array<Vertex,4> vertices{};
    unsigned count{};
    bool material_only{};
    bool viewport_space{}; // authored display coverage, not camera-projected artwork
    ::at1::hud_source::TextureSource texture{};
    scene_source::WorldMaterialValues material{};
    std::array<std::uint16_t,2> sample_u{}; // half-open texel span in the original UV period
    std::uint64_t frame{};
};
struct SamplingOverrides {
    std::optional<ImagePaint> paint;
    std::optional<std::array<std::uint16_t,4>> linear_cell; // inclusive atlas bounds for a native screen quad
};
struct Draw : Primitive, SamplingOverrides {
    std::shared_ptr<const EffectGeometry> effect_geometry;
    std::shared_ptr<const at1_authored_effect_ingress::Receipt> effect_alternative;
    std::shared_ptr<const void> surface_lease;
    std::optional<::at1::hud_source::Pair> hud;
    std::optional<::at1::native_ui::Canvas> canvas;
    std::optional<CaptionPaint> caption;
    ::at1::display_resources::RasterBand raster_band;
};
// A source grid stores two quadwords per point; the final word is padding.
// Keep the native vertex packing and ADC topology with the render consumer.
struct GridPoint {
    std::uint32_t x,y,z,control;
    float s,t,q;

    bool suppresses_triangle() const noexcept {return (control&0x8000u)!=0;}
    Vertex vertex(std::uint32_t tint) const noexcept {
        return {x&65535u,y&65535u,z&0xffffffu,tint,0,0,s,t,q,std::uint8_t((control>>4)&255u)};
    }
};
static_assert(sizeof(GridPoint)==28 && offsetof(GridPoint,s)==16 && std::is_trivially_copyable_v<GridPoint>);
// One immutable, ordered section of source triangles. The provoking
// vertex and per-triangle ADC suppression belong to the source ordering.
class DepthMesh;
struct TriangleRun {
    static constexpr unsigned max_triangles=360;
    Draw draw;
    std::vector<Vertex> vertices;
    using Indices=std::array<std::uint8_t,3>;
    std::vector<Indices> indices;
    enum class Topology {fan,strip,indexed,depth};
    Topology topology{Topology::fan};
    std::bitset<max_triangles> suppressed;
    std::vector<GridPoint> grid;
    std::uint32_t grid_tint{};
    std::shared_ptr<const DepthMesh> depth_mesh;
    unsigned first_face{},face_count{};
    bool suppresses(std::size_t triangle) const noexcept {
        return grid.empty() ? suppressed[triangle] : grid[triangle+2].suppresses_triangle();
    }
};
using SubmitRun=bool (*)(Cpu &,TriangleRun);
inline std::atomic<SubmitRun> submit_run{};

// A successful submission owns the complete draw at its original FIFO position.
using Submit=bool (*)(Cpu &,const Draw &);
inline std::atomic<Submit> submit{};
// Source material setters share the draw order without manufacturing a
// primitive. The consumer owns these values before the source call returns.
using SubmitMaterial=bool (*)(Cpu &,const scene_source::WorldMaterial &);
inline std::atomic<SubmitMaterial> submit_material{};
} // namespace ps2::screen_source
