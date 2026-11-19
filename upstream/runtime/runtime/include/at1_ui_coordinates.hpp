#pragma once
// One logical 2D domain for native layout, source-bound HUD composition and
// pointer picking. Display size/DPI changes the viewport, never the layout.
#include <array>
#include <cmath>
#include <cstdint>

namespace at1::ui_coordinates {
inline constexpr int width = 640, height = 448;
inline constexpr int normalized_extent = 65536;
inline constexpr int gs_units = 16, gs_origin_x = 1728, gs_origin_y = 1824;
struct Point { double x{}, y{}; };
struct Rect { int left{}, top{}, right{}, bottom{}; }; // half-open logical pixels
struct Viewport {
    double left{}, top{}, width{}, height{}; // same host units as the event
    std::uint64_t revision{}; // resize/DPI/crop/composition invalidates old hits
};
inline bool valid(Viewport v) noexcept {
    return v.revision && std::isfinite(v.left) && std::isfinite(v.top) &&
        std::isfinite(v.width) && std::isfinite(v.height) && v.width > 0 && v.height > 0 &&
        std::isfinite(v.left + v.width) && std::isfinite(v.top + v.height) &&
        v.left + v.width > v.left && v.top + v.height > v.top;
}
inline bool inside(Point p) noexcept {
    return p.x >= 0 && p.x < width && p.y >= 0 && p.y < height;
}
// Validate once at the publication/event boundary. Intermediate logical
// positions retain their fraction; a click never rounds onto a neighboring row.
inline Point to_logical(Viewport v, Point p) noexcept {
    return {(p.x - v.left) / v.width * width, (p.y - v.top) / v.height * height};
}
inline Point to_host(Viewport v, Point p) noexcept {
    return {v.left + p.x / width * v.width, v.top + p.y / height * v.height};
}
inline bool pick(Viewport v, Point host, Point &logical) noexcept {
    if (!valid(v) || !std::isfinite(host.x) || !std::isfinite(host.y) ||
        host.x < v.left || host.x >= v.left + v.width ||
        host.y < v.top || host.y >= v.top + v.height) return false;
    const auto result = to_logical(v, host);
    if (!inside(result)) return false;
    logical = result;
    return true;
}
inline bool contains(Rect r, Point p) noexcept {
    return p.x >= r.left && p.x < r.right && p.y >= r.top && p.y < r.bottom;
}
enum class Anchor : int { center = width / 2, right = width };
// x' = anchor + 3/4 * (x-anchor). Units are selected by the consumer:
// logical pixels, quarter-pixels for UI bounds, or 12.4 for original GS stores.
constexpr std::int64_t wide_numerator(std::int64_t x, std::int64_t anchor) noexcept {
    return 3 * x + anchor;
}
constexpr double wide_x(double x, Anchor anchor = Anchor::center) noexcept {
    return (3.0 * x + int(anchor)) / 4.0;
}
constexpr double original_x(double x, Anchor anchor = Anchor::center) noexcept {
    return (4.0 * x - int(anchor)) / 3.0;
}
constexpr std::int64_t floor_div(std::int64_t value, std::int64_t divisor) noexcept {
    const auto quotient = value / divisor, remainder = value % divisor;
    return quotient - (remainder < 0);
}
constexpr std::int64_t ceil_div(std::int64_t value, std::int64_t divisor) noexcept {
    const auto quotient = value / divisor, remainder = value % divisor;
    return quotient + (remainder > 0);
}
// Quantize only an actual raster/store boundary, never a layout intermediate.
constexpr int wide_floor(int x, Anchor anchor = Anchor::center) noexcept {
    return int(floor_div(wide_numerator(x, int(anchor)), 4));
}
constexpr int wide_ceil(int x, Anchor anchor = Anchor::center) noexcept {
    return int(ceil_div(wide_numerator(x, int(anchor)), 4));
}
constexpr std::uint64_t wide_gs_xyz(std::uint64_t xyz, Anchor anchor = Anchor::center) noexcept {
    const auto x = xyz & 0xffffu;
    const auto origin = (gs_origin_x + int(anchor)) * gs_units;
    return (xyz & ~std::uint64_t{0xffff}) |
        std::uint64_t(floor_div(wide_numerator(std::int64_t(x), origin), 4));
}
// The normalized transport remains [0,65536), including its last fractional
// sample. A safe-area UI uses the same affine as its visible HUD/text packets.
constexpr Viewport normalized_viewport(bool wide, std::uint64_t revision) noexcept {
    return {wide ? normalized_extent / 8.0 : 0.0, 0.0,
            wide ? normalized_extent * 3.0 / 4.0 : double(normalized_extent),
            double(normalized_extent), revision};
}
constexpr bool normalized_point(int x, int y) noexcept {
    return x >= 0 && x < normalized_extent && y >= 0 && y < normalized_extent;
}
// Bounds may be integral, quarter-pixel, fixed16, or fixed96 after the native
// glyph pen's fixed24 advance and the 3/4 affine. Cross multiplication keeps
// fractional right/bottom edges exact and excludes them consistently.
constexpr bool normalized_hit(int x, int y, const std::array<int,4> &bounds, int units = 1) noexcept {
    if (!normalized_point(x, y) || (units != 1 && units != 4 && units != 16 && units != 96) ||
        bounds[0] >= bounds[2] || bounds[1] >= bounds[3]) return false;
    const auto px = std::int64_t(x) * width * units, py = std::int64_t(y) * height * units;
    return px >= std::int64_t(bounds[0]) * normalized_extent &&
           px < std::int64_t(bounds[2]) * normalized_extent &&
           py >= std::int64_t(bounds[1]) * normalized_extent &&
           py < std::int64_t(bounds[3]) * normalized_extent;
}
constexpr std::array<int,4> normalized_bounds(const std::array<int,4> &bounds, int units = 1) noexcept {
    if ((units != 1 && units != 4 && units != 16 && units != 96) || bounds[0] < 0 || bounds[1] < 0 ||
        bounds[2] > width * units || bounds[3] > height * units ||
        bounds[0] >= bounds[2] || bounds[1] >= bounds[3]) return {};
    // BOTH endpoints use ceil: n < fractional_right is represented by
    // n < ceil(fractional_right), not floor (which loses the last valid sample).
    return {int(ceil_div(std::int64_t(bounds[0]) * normalized_extent, width * units)),
            int(ceil_div(std::int64_t(bounds[1]) * normalized_extent, height * units)),
            int(ceil_div(std::int64_t(bounds[2]) * normalized_extent, width * units)),
            int(ceil_div(std::int64_t(bounds[3]) * normalized_extent, height * units))};
}
}
