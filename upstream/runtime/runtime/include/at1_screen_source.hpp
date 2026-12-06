#pragma once
#include "at1_scene_source.hpp"
#include "at1_hud_source.hpp"
#include "at1_native_ui.hpp"
#include "at1_native_capture.hpp"
#include <array>
#include <atomic>
#include <cstdint>
#include <optional>
#include <vector>

namespace ps2 { struct Cpu; }
namespace ps2::screen_source {
// Completed source values, captured before the author would have written a
// transport envelope. Positions and fixed UVs retain the source's 12.4 units;
// texture resources have native identities independent of their source words.
struct Vertex {
    std::uint32_t x{},y{},z{},rgba{};
    std::uint32_t u{},v{};
    float s{},t{},q=1.f;
    std::uint8_t fog{};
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
struct Draw {
    scene_source::WorldTopology topology=scene_source::WorldTopology::rectangle;
    unsigned context{};
    bool smooth{},textured{},fog{},blend{},antialias{},fixed_uv=true;
    std::array<Vertex,4> vertices{};
    unsigned count{};
    bool material_only{};
    ::at1::hud_source::TextureSource texture{};
    scene_source::WorldMaterialValues material{};
    std::shared_ptr<const void> surface_lease;
    std::optional<::at1::hud_source::Pair> hud;
    std::optional<::at1::native_ui::Canvas> canvas;
    std::optional<ImagePaint> paint;
    std::array<std::uint16_t,2> sample_u{}; // half-open texel span in the original UV period
    std::optional<std::array<std::uint16_t,4>> linear_cell; // inclusive atlas bounds for a native screen quad
    ::at1::display_resources::RasterBand raster_band;
    std::uint64_t frame{};
};
// A complete source-authored fan group shares one material and one center.
// A center and closing point alone still publish the material.
struct TriangleFan {
    static constexpr unsigned max_triangles=360;
    Draw draw;
    std::vector<Vertex> vertices;
};
using SubmitFan=bool (*)(Cpu &,TriangleFan);
inline std::atomic<SubmitFan> submit_fan{};

// Shares the renderer's world-work queue. A successful call owns a copy of
// all values before returning; a source writer never emits a second path.
using Submit=bool (*)(Cpu &,const Draw &);
inline std::atomic<Submit> submit{};
// Source material setters share the draw order without manufacturing a
// primitive. The consumer owns these values before the source call returns.
using SubmitMaterial=bool (*)(Cpu &,const scene_source::WorldMaterial &);
inline std::atomic<SubmitMaterial> submit_material{};
} // namespace ps2::screen_source
