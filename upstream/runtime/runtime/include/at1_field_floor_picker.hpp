#pragma once

#include "at1_field_grid.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <span>

namespace at1::field_grid {
namespace floor_picker_detail {

using Bytes = std::span<const std::uint8_t>;
using World = std::array<float, 3>;
using Columns = std::array<float, 16>;

[[nodiscard]] inline bool has(Bytes ram, std::size_t address, std::size_t size) {
    return address <= ram.size() && size <= ram.size() - address;
}

// Caller has proved the span, and the field ABI uses little-endian words.
[[nodiscard]] inline bool overlaps(std::size_t a, std::size_t n, std::size_t b, std::size_t m) {
    return (a <= b) ? b - a < n : a - b < m;
}

[[nodiscard]] inline std::uint32_t read32(Bytes ram, std::size_t address) {
    return std::uint32_t(ram[address]) | (std::uint32_t(ram[address + 1]) << 8) |
           (std::uint32_t(ram[address + 2]) << 16) | (std::uint32_t(ram[address + 3]) << 24);
}

struct Plane { double y, dx, dz; };

[[nodiscard]] inline Plane local_plane(Record record) {
    const double y0 = -double(record.height0) * kHeightUnit;
    const double y1 = -double(record.height1) * kHeightUnit;
    const double delta = (y1 - y0) / kCellSize;
    switch (record.shape()) {
    case 17: return {y1, -delta, 0.0};
    case 18: return {y0, 0.0, delta};
    case 19: return {y1, 0.0, -delta};
    case 20: return {y0, delta, 0.0};
    default: return {y1, 0.0, 0.0};
    }
}

[[nodiscard]] inline bool contains(Footprint polygon, double x, double z) {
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

// Pick a unique, nearby geometric floor, not a route. Caller is responsible
// for proving the map/camera lifetimes and feeding canonical, already-biased
// GS XY 12.4 coordinates from the same presented viewport as the click.
[[nodiscard]] inline std::optional<std::array<float, 3>> pick(
    std::span<const std::uint8_t> ram, std::uint32_t map,
    const std::array<float, 16>& clip_columns, int screen_x16, int screen_y16,
    std::array<float, 3> start) {
    using namespace floor_picker_detail;
    constexpr int radius_cells = 4;
    constexpr unsigned record_budget = 4096;
    constexpr double radius = radius_cells * double(kCellSize);
    constexpr double epsilon = 0.005;
    // The canonical source rectangle in original GS 12.4 units.
    constexpr int x_min = 1728 * 16, x_end = (1728 + 640) * 16;
    constexpr int y_min = 1824 * 16, y_end = (1824 + 448) * 16;
    if (!map || (map & 3u) || !has(ram, map, 16) ||
        screen_x16 < x_min || screen_x16 >= x_end || screen_y16 < y_min || screen_y16 >= y_end ||
        !std::all_of(start.begin(), start.end(), [](float v) { return std::isfinite(v); }) ||
        !std::all_of(clip_columns.begin(), clip_columns.end(), [](float v) { return std::isfinite(v); }))
        return {};

    const unsigned width = ram[map + 2u], depth = ram[map + 3u];
    const std::uint32_t cells = read32(ram, map + 12u);
    const auto cell_bytes = std::size_t(width) * depth * 8u;
    if (!width || !depth || !cells || (cells & 3u) ||
        !has(ram, cells, cell_bytes) || overlaps(cells, cell_bytes, map, 16) ||
        !(start[0] >= 0 && start[0] < width * double(kCellSize) &&
          start[2] >= 0 && start[2] < depth * double(kCellSize)))
        return {};

    const auto& m = clip_columns;
    if (std::max({std::abs(m[3]), std::abs(m[7]), std::abs(m[11])}) <= 1e-12f)
        return {}; // Retail perspective witness only.

    const int sx = static_cast<int>(start[0] / double(kCellSize));
    const int sz = static_cast<int>(start[2] / double(kCellSize));
    std::array<std::array<double, 4>, 2> equations{};
    for (unsigned r = 0; r < 2; ++r) {
        const double screen = (r ? screen_y16 : screen_x16) / 16.0;
        for (unsigned c = 0; c < 4; ++c)
            equations[r][c] = m[c * 4 + r] - screen * m[c * 4 + 3];
    }

    std::optional<World> candidate;
    unsigned examined = 0;
    for (int z = std::max(0, sz - radius_cells); z <= std::min(int(depth) - 1, sz + radius_cells); ++z) {
        for (int x = std::max(0, sx - radius_cells); x <= std::min(int(width) - 1, sx + radius_cells); ++x) {
            const std::size_t cell = std::size_t(cells) + (std::size_t(z) * width + x) * 8u;
            const unsigned count = ram[cell];
            if (!count) continue;
            const std::uint32_t records = read32(ram, cell + 4u);
            if (!records || !has(ram, records, count * 3u) ||
                overlaps(records, count * 3u, cells, cell_bytes) ||
                overlaps(records, count * 3u, map, 16) ||
                count > record_budget - examined)
                return {};
            examined += count;
            const double base_x = x * double(kCellSize), base_z = z * double(kCellSize);
            for (unsigned i = 0; i < count; ++i) {
                const std::size_t rec = std::size_t(records) + i * 3u;
                const Record record{ram[rec], ram[rec + 1], ram[rec + 2]};
                const Footprint polygon = decode_footprint(record);
                if (!polygon.count) return {};
                const Plane plane = local_plane(record);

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
                const auto wy = decode_height(record, x, z, {float(wx), float(wz)});
                if (!wy) return {};
                const double w = m[3] * wx + m[7] * *wy + m[11] * wz + m[15];
                const double w_scale = std::abs(m[3] * wx) + std::abs(m[7] * *wy) +
                                       std::abs(m[11] * wz) + std::abs(m[15]);
                if (!(w > 1e-8 * w_scale)) continue;
                if (std::hypot(wx - start[0], wz - start[2]) > radius) continue;

                // Distinct plausible local layers, unsupported actor categories,
                // or a different height tier are not unambiguous destinations.
                if (record.collision_category() != 0 || std::abs(*wy - start[1]) > kHeightUnit + epsilon)
                    return {};
                if (candidate) return {}; // Also refuse shared/duplicate projected edges.
                candidate = World{float(wx), *wy, float(wz)};
            }
        }
    }
    return candidate;
}

} // namespace at1::field_grid
