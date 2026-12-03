#pragma once

#include "at1_field_collision.hpp"

#include <array>
#include <cmath>

namespace at1::field_grid {

struct ActorFoot {
    Point center;
    float height, radius;
};

struct SupportBands {
    std::array<float, 4> nearer;
    std::array<float, 4> farther;
};

namespace support_detail {

[[nodiscard]] inline int cell_axis(float position) {
    namespace fp = ps2::fp;
    std::uint32_t status = 0;
    const auto offset = fp::ee::add(status, std::bit_cast<std::uint32_t>(position),
                                   std::bit_cast<std::uint32_t>(0.001f));
    return std::bit_cast<std::int32_t>(fp::cvt_w_s(fp::ee::div(status, offset,
        std::bit_cast<std::uint32_t>(kCellSize))));
}

[[nodiscard]] inline bool intersects(const Footprint& footprint, Point center, float radius) {
    if (!footprint.count) return false;
    const double r_squared = double(radius) * radius;
    bool inside = true;
    for (unsigned i = 0; i < footprint.count; ++i) {
        const auto& a = footprint.vertices[i];
        const auto& b = footprint.vertices[(i + 1) % footprint.count];
        const double edge_x = double(b.x) - a.x, edge_z = double(b.z) - a.z;
        const double x = double(center.x) - a.x, z = double(center.z) - a.z;
        const double cross = edge_x * z - edge_z * x;
        inside = inside && cross <= 0.0;
        if (radius < 0.0f) continue;

        const double projection = edge_x * x + edge_z * z;
        const double length_squared = edge_x * edge_x + edge_z * edge_z;
        if (projection <= 0.0) {
            if (x * x + z * z <= r_squared) return true;
        } else if (projection >= length_squared) {
            const double last_x = x - edge_x, last_z = z - edge_z;
            if (last_x * last_x + last_z * last_z <= r_squared) return true;
        } else if (cross * cross <= r_squared * length_squared) {
            return true;
        }
    }
    return inside;
}

} // namespace support_detail

// Slot correspondence is shared with the authored dynamic floor volumes.
// Their results seed the envelopes before the terrain query contributes.
// The return counts visited layers for the EE adapter's scheduling boundary.
inline unsigned sample_support(const CollisionField& field, const ActorFoot& foot, SupportBands& bands) {
    using namespace support_detail;
    if (!std::isfinite(foot.center.x) || !std::isfinite(foot.center.z) ||
        !std::isfinite(foot.height) || !std::isfinite(foot.radius)) return 0;

    const int x = cell_axis(foot.center.x), z = cell_axis(foot.center.z);
    if (x < -1 || z < -1 || x > field.width() || z > field.depth()) return 0;
    const int dx = foot.center.x > source_cell_axis(float(x) + 0.5f) ? 1 : -1;
    const int dz = foot.center.z > source_cell_axis(float(z) + 0.5f) ? 1 : -1;
    const std::array cells{
        field.cell(x,z), field.cell(x+dx,z+dz), field.cell(x+dx,z), field.cell(x,z+dz),
    };

    std::uint32_t status = 0;
    const float minimum = std::bit_cast<float>(ps2::fp::ee::sub(status,
        std::bit_cast<std::uint32_t>(foot.height), std::bit_cast<std::uint32_t>(kHeightUnit)));
    constexpr float empty = -256.0f * kHeightUnit;
    unsigned visited = 0;
    for (unsigned i = 0; i < cells.size(); ++i) {
        const auto* cell = cells[i];
        if (!cell || !cell->valid) continue;
        const Point local{foot.center.x - cell->origin.x, foot.center.z - cell->origin.z};
        float support = empty;
        for (const auto& layer : field.layers(*cell)) {
            ++visited;
            const float y = layer.height(cell->origin, foot.center);
            if (y < minimum || !intersects(layer.footprint(), local, foot.radius)) continue;
            support = y;
            if (support < bands.nearer[i]) bands.nearer[i] = support;
            // The authored layer order resolves overlapping floors. The
            // original residual covers nothing after the first accepted layer.
            break;
        }
        if (bands.farther[i] <= empty || support < bands.farther[i]) bands.farther[i] = support;
    }
    return visited;
}

} // namespace at1::field_grid
