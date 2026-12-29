#pragma once

#include "at1_camera_projection.hpp"
#include "ps2/ui_coordinates.hpp"
#include <array>

namespace at1::ui_coordinates {
using ps2::ui_geometry::reference_height;
using ps2::ui_geometry::Point;
using ps2::ui_geometry::RectD;
using ps2::ui_geometry::Edge;
using ps2::ui_geometry::dock_offset;
using ps2::ui_geometry::DisplayMetrics;
using ps2::ui_geometry::CanvasSpace;
using ps2::ui_geometry::valid;
using ps2::ui_geometry::make_canvas;
using ps2::ui_geometry::intersect;
using ps2::ui_geometry::canvas_bounds;

// Authenticated original packets, captured widget bounds and source captions
// use the original coordinate system only at this hardware/game boundary.
// It is independent of the window canvas and never determines native layout.
namespace source {
inline constexpr int width = 640, height = 448;
inline constexpr int normalized_extent = 65536;
inline constexpr int gs_units = 16, gs_origin_x = 1728, gs_origin_y = 1824;
using Point = ::at1::ui_coordinates::Point;
constexpr Point gs_point(std::uint64_t xyz) noexcept {
    return {(double(xyz&0xffffu)/gs_units)-gs_origin_x,
            (double((xyz>>16)&0xffffu)/gs_units)-gs_origin_y};
}

using ps2::source_geometry::Rect;
using ps2::source_geometry::AxisDock;
using ps2::source_geometry::GroupOffset;
using ps2::source_geometry::PixelSpan;
using ps2::source_geometry::CanvasSpan;
using ps2::source_geometry::SamplingPhase;
using ps2::source_geometry::sampling_phase;
using ps2::source_geometry::projected_span;
using ps2::source_geometry::dock_group;
using ps2::source_geometry::Viewport;
using ps2::source_geometry::valid;
using ps2::source_geometry::contains;
using ps2::source_geometry::floor_fixed;
using ps2::source_geometry::floor_div;
using ps2::source_geometry::ceil_div;
using RowStack = ps2::source_geometry::RowStack<width, height>;
using HorizontalPlacement = ps2::source_geometry::HorizontalPlacement<width>;

// Validate once at the publication/event boundary. Intermediate logical
// positions retain their fraction; a click never rounds onto a neighboring row.
inline Point to_logical(Viewport v, Point p) noexcept {
    return {(p.x - v.left) / v.width * width, (p.y - v.top) / v.height * height};
}
enum class Anchor : int { center = width / 2, right = width };
// The legacy pointer maps use quarter units of their input lattice (fixed64
// or fixed96). Quantize the mapped endpoint only at that transport boundary.
constexpr std::int64_t wide_numerator(std::int64_t x, std::int64_t anchor,
                                      float x_scale = camera::active_x_scale()) noexcept {
    return floor_fixed(camera::project_x(4.0*x,8.0*anchor,x_scale));
}
constexpr double wide_x(double x, Anchor anchor = Anchor::center,
                        float x_scale = camera::active_x_scale()) noexcept {
    return camera::project_x(x,2.0*int(anchor),x_scale);
}
constexpr double original_x(double x, Anchor anchor = Anchor::center,
                            float x_scale = camera::active_x_scale()) noexcept {
    return camera::unproject_x(x,2.0*int(anchor),x_scale);
}
// Dock a group at its original left inset in the widened scene. Preserve
// its logical size and use one integer displacement for sprites, ink and input.
constexpr int left_dock_delta(float x_scale = camera::active_x_scale()) noexcept {
    return x_scale>0.f && x_scale<1.f ? int(original_x(0.0,Anchor::center,x_scale)) : 0;
}
constexpr std::uint64_t wide_gs_xyz(std::uint64_t xyz, Anchor anchor = Anchor::center,
                                    float x_scale = camera::active_x_scale()) noexcept {
    const auto x = xyz & 0xffffu;
    const auto pivot = (gs_origin_x + int(anchor)) * gs_units;
    return (xyz & ~std::uint64_t{0xffff}) |
        std::uint64_t(floor_fixed(camera::project_x(double(x),2.0*pivot,x_scale)));
}
// The normalized transport remains [0,65536), including its last fractional
// sample. A safe-area UI uses the same affine as its visible HUD/text packets.
inline Viewport normalized_viewport(bool wide, std::uint64_t revision) noexcept {
    const auto x_scale=wide ? camera::active_x_scale() : camera::classic_x_scale;
    return {camera::project_x(0.0,normalized_extent,x_scale), 0.0,
            double(normalized_extent)*x_scale,
            double(normalized_extent), revision};
}
constexpr bool normalized_point(int x, int y) noexcept {
    return x >= 0 && x < normalized_extent && y >= 0 && y < normalized_extent;
}
// Bounds may be integral, quarter-pixel, fixed16, fixed64 after native scene
// projection, or fixed96 for the glyph pen. Cross multiplication keeps
// fractional right/bottom edges exact and excludes them consistently.
constexpr bool normalized_hit(int x, int y, const std::array<int,4> &bounds, int units = 1) noexcept {
    if (!normalized_point(x, y) || (units != 1 && units != 4 && units != 16 && units != 64 && units != 96) ||
        bounds[0] >= bounds[2] || bounds[1] >= bounds[3]) return false;
    const auto px = std::int64_t(x) * width * units, py = std::int64_t(y) * height * units;
    return px >= std::int64_t(bounds[0]) * normalized_extent &&
           px < std::int64_t(bounds[2]) * normalized_extent &&
           py >= std::int64_t(bounds[1]) * normalized_extent &&
           py < std::int64_t(bounds[3]) * normalized_extent;
}
constexpr std::array<int,4> normalized_bounds(const std::array<int,4> &bounds, int units = 1) noexcept {
    if ((units != 1 && units != 4 && units != 16 && units != 64 && units != 96) || bounds[0] < 0 || bounds[1] < 0 ||
        bounds[2] > width * units || bounds[3] > height * units ||
        bounds[0] >= bounds[2] || bounds[1] >= bounds[3]) return {};
    // BOTH endpoints use ceil: n < fractional_right is represented by
    // n < ceil(fractional_right), not floor (which loses the last valid sample).
    return {int(ceil_div(std::int64_t(bounds[0]) * normalized_extent, width * units)),
            int(ceil_div(std::int64_t(bounds[1]) * normalized_extent, height * units)),
            int(ceil_div(std::int64_t(bounds[2]) * normalized_extent, width * units)),
            int(ceil_div(std::int64_t(bounds[3]) * normalized_extent, height * units))};
}
} // namespace source
} // namespace at1::ui_coordinates
