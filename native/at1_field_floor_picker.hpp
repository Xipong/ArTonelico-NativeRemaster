#pragma once

#include "at1_field_collision.hpp"
#include "at1_scene_visibility.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <span>

namespace at1::field_grid {
namespace floor_picker_detail {

using World = std::array<float, 3>;

[[nodiscard]] inline bool contains(const Footprint& polygon, double x, double z) {
    // All proven footprints wind clockwise in local X/Z.
    constexpr double edge_epsilon = 1e-6 * kCellSize * kCellSize;
    for (unsigned i = 0; i < polygon.count; ++i) {
        const auto a = polygon.vertices[i];
        const auto b = polygon.vertices[(i + 1u) % polygon.count];
        if ((b.x - a.x) * (z - a.z) - (b.z - a.z) * (x - a.x) > edge_epsilon)
            return false;
    }
    return polygon.count != 0;
}

} // namespace floor_picker_detail

// Input is normalized in the displayed viewport. The source chart can
// extend beyond the classic horizontal bounds after inverse projection.
[[nodiscard]] inline std::optional<std::array<float, 3>> pick(
    const CollisionField& field,
    const std::array<float, 16>& clip_columns, int viewport_x, int viewport_y,
    float x_scale, std::array<float, 3> start) {
    using namespace floor_picker_detail;
    namespace scene = ps2::at1_scene_visibility;
    constexpr int radius_cells = 4;
    constexpr unsigned record_budget = 4096;
    constexpr double radius = radius_cells * double(kCellSize);
    constexpr double epsilon = 0.005;
    constexpr int viewport_units = 65536;
    if (viewport_x < 0 || viewport_x >= viewport_units || viewport_y < 0 || viewport_y >= viewport_units ||
        !(x_scale > 0.f && x_scale <= camera::classic_x_scale) ||
        !std::all_of(start.begin(), start.end(), [](float v) { return std::isfinite(v); }) ||
        !std::all_of(clip_columns.begin(), clip_columns.end(), [](float v) { return std::isfinite(v); }))
        return {};

    const auto width = field.width(), depth = field.depth();
    if (!(start[0] >= 0 && start[0] < width * double(kCellSize) &&
          start[2] >= 0 && start[2] < depth * double(kCellSize)))
        return {};

    const auto& m = clip_columns;
    if (std::max({std::abs(m[3]), std::abs(m[7]), std::abs(m[11])}) <= 1e-12f)
        return {}; // Retail perspective witness only.

    const int sx = static_cast<int>(start[0] / double(kCellSize));
    const int sz = static_cast<int>(start[2] / double(kCellSize));
    const double x = double(viewport_x) * scene::logical_width / viewport_units;
    const double y = double(viewport_y) * scene::logical_height / viewport_units;
    const std::array screen{
        scene::source_origin_x16 / 16.0 + camera::unproject_x(x, scene::logical_width, x_scale),
        scene::source_origin_y16 / 16.0 + y,
    };
    std::array<std::array<double, 4>, 2> equations{};
    for (unsigned r = 0; r < screen.size(); ++r) {
        for (unsigned c = 0; c < 4; ++c)
            equations[r][c] = m[c * 4 + r] - screen[r] * m[c * 4 + 3];
    }

    std::optional<World> candidate;
    unsigned examined = 0;
    for (int z = std::max(0, sz - radius_cells); z <= std::min(depth - 1, sz + radius_cells); ++z) {
        for (int x = std::max(0, sx - radius_cells); x <= std::min(width - 1, sx + radius_cells); ++x) {
            const auto& cell = *field.cell(x, z);
            if (!cell.valid || cell.size > record_budget - examined)
                return {};
            examined += cell.size;
            const double base_x = x * double(kCellSize), base_z = z * double(kCellSize);
            for (const auto& layer : field.layers(cell)) {
                const auto& polygon = layer.footprint();
                if (!polygon.count) return {};
                const Plane& plane = layer.picking_plane;

                // Substitute floor Y into the two projective XY equations,
                // solve for local x,z, and enforce the source polygon boundary.
                std::array<double, 2> a{}, b{}, rhs{};
                for (unsigned r = 0; r < 2; ++r) {
                    const auto& e = equations[r];
                    a[r] = e[0] + e[1] * plane.dx;
                    b[r] = e[2] + e[1] * plane.dz;
                    rhs[r] = -(e[0] * base_x + e[2] * base_z + e[1] * plane.y + e[3]);
                }
                const double det = a[0] * b[1] - b[0] * a[1];
                const double scale = std::hypot(a[0], b[0]) * std::hypot(a[1], b[1]);
                if (!(std::abs(det) > 1e-9 * scale)) return {};
                const double lx = (rhs[0] * b[1] - b[0] * rhs[1]) / det;
                const double lz = (a[0] * rhs[1] - rhs[0] * a[1]) / det;
                if (!std::isfinite(lx) || !std::isfinite(lz) || !contains(polygon, lx, lz))
                    continue;
                const double wx = base_x + lx, wz = base_z + lz;
                const float wy = layer.height(cell.origin, {float(wx), float(wz)});
                const double w = m[3] * wx + m[7] * wy + m[11] * wz + m[15];
                const double w_scale = std::abs(m[3] * wx) + std::abs(m[7] * wy) +
                                       std::abs(m[11] * wz) + std::abs(m[15]);
                if (!(w > 1e-8 * w_scale)) continue;
                if (std::hypot(wx - start[0], wz - start[2]) > radius) continue;

                // Distinct plausible local layers, unsupported actor categories,
                // or a different height tier are not unambiguous destinations.
                if (layer.category != 0 || std::abs(wy - start[1]) > kHeightUnit + epsilon)
                    return {};
                if (candidate) return {}; // Also refuse shared/duplicate projected edges.
                candidate = World{float(wx), wy, float(wz)};
            }
        }
    }
    return candidate;
}

} // namespace at1::field_grid
