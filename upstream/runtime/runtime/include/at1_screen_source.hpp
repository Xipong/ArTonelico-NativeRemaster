#pragma once
#include "at1_scene_source.hpp"
#include "at1_effect_sample.hpp"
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
// A viewport draw bypasses camera projection. A source-right-edge draw
// still projects normally, but may not paint past the original right edge.
enum class Projection : std::uint8_t { scene, viewport, source_right_edge };

struct Primitive {
    bool operator==(const Primitive &) const=default;
    scene_source::WorldTopology topology=scene_source::WorldTopology::rectangle;
    unsigned context{};
    bool smooth{},textured{},fog{},blend{},antialias{},fixed_uv=true;
    std::array<Vertex,4> vertices{};
    unsigned count{};
    bool material_only{};
    Projection projection{};
    ::at1::hud_source::TextureSource texture{};
    scene_source::WorldMaterialValues material{};
    // Half-open texel spans in the original UV period. A split or rotated
    // primitive keeps the entire source cell, not its own UV extrema.
    std::array<std::uint16_t,2> sample_u{},sample_v{};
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

// Only the sprite writer knows the authored cell. Enlargement can stop at
// the final center, stretching can stop between centers, and a mirrored
// writer may place both endpoints in the following repeat period.
inline bool bound_sprite_cell(Draw &draw,unsigned left,unsigned top,unsigned right,unsigned bottom) noexcept {
    using T=scene_source::WorldTopology;
    const bool quad=draw.topology==T::strip && draw.count==4;
    if((!quad && (draw.topology!=T::rectangle || draw.count!=2)) || !draw.fixed_uv || !draw.textured ||
       !draw.texture.image || draw.texture.surface || draw.canvas || draw.paint || draw.caption || draw.linear_cell)
        return false;
    const auto &a=draw.vertices[0],&b=draw.vertices[draw.count-1];
    if(quad && (draw.vertices[1].u!=b.u || draw.vertices[1].v!=a.v ||
                draw.vertices[2].u!=a.u || draw.vertices[2].v!=b.v))return false;
    const auto span=[](unsigned first,unsigned last,unsigned lo,unsigned hi,unsigned exponent) {
        std::array<std::uint16_t,2> result{};
        if(exponent>10 || lo>hi || hi>=(1u<<exponent))return result;
        const auto period=(first/16)&~((1u<<exponent)-1u);
        lo+=period;hi+=period;
        if(first<=last) {
            if(first!=lo*16+8 || last<hi*16+8 || last>hi*16+24)return result;
        } else if(first!=hi*16+8 || last+8!=lo*16)return result;
        return std::array{std::uint16_t(lo),std::uint16_t(hi+1)};
    };
    const auto tex0=draw.texture.tex0;
    const auto u=span(a.u,b.u,left,right,(tex0>>26)&15u);
    const auto v=span(a.v,b.v,top,bottom,(tex0>>30)&15u);
    if(!u[1] || !v[1])return false;
    draw.sample_u=u;draw.sample_v=v;
    return true;
}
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
