#include "at1_field_movement.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <stdexcept>

namespace {
using namespace at1::field_grid;

void check(bool result) {
    if (!result) throw std::runtime_error("field grid decoder contract mismatch");
}

void near(float actual, float expected) {
    check(std::abs(actual - expected) < 0.005f);
}
}

namespace {
void movement_probe_parity() {
    // All authored shapes plus empty and collapsed dynamic contours. Reuse
    // must not change any projection word, ordering, or signed zero.
    const std::array bases{Point{}, Point{-0.0f, 0.0f},
                           Point{source_cell_axis(254), source_cell_axis(253)},
                           Point{91.25f, -22.75f}};
    const auto bits = [](float v) { return std::bit_cast<std::uint32_t>(v); };
    const auto equal = [&](const EdgeProjection& a, const EdgeProjection& b) {
        return a.touches == b.touches && a.proper_projection == b.proper_projection &&
            bits(a.displacement.x) == bits(b.displacement.x) &&
            bits(a.displacement.y) == bits(b.displacement.y) &&
            bits(a.displacement.z) == bits(b.displacement.z);
    };
    for (unsigned shape = 0; shape <= 22; ++shape) {
        Footprint footprint = shape == 22 ? detail::quad({}, {}, {}, {}) :
            decode_footprint({std::uint8_t(shape)});
        for (auto base : bases) for (float radius : {-1.0f, -0.0f, 0.0f, 9.0f, 150.0f}) {
            for (float u : {-35.0f, 0.0f, 25.0f, 60.0f, 100.0f})
            for (float v : {-30.0f, -0.0f, 45.0f, 80.0f}) {
                const Position p{base.x + u, 0, base.z + v};
                WorldFootprintEdges edges(footprint, base);
                for (unsigned edge = 0; edge < footprint.count; ++edge) {
                    const auto expected = project_edge(p, world_vertex(base, footprint.vertices[edge]),
                        world_vertex(base, footprint.vertices[(edge + 1) % footprint.count]), radius);
                    check(equal(edges.project(edge, p, radius), expected));
                }
            }
        }
    }

    // Legacy crossing has two independent half-cell probes on each axis.
    // Compare the entire resulting authored order, including margin rejects.
    const auto old_half = [](float x) {
        return x > source_cell_axis(float(support_detail::cell_axis(x)) + 0.5f);
    };
    for (int cell = -3; cell <= 259; ++cell) {
        const float k = source_cell_axis(float(cell) + 0.5f);
        const std::array samples{k - 12, std::nextafter(k, -INFINITY), k,
            std::nextafter(k, INFINITY), k + 32, -INFINITY, INFINITY, NAN};
        for (float u : samples) for (float v : samples) {
            const Point from{u, v}, candidate{v, u + 1};
            const bool switched = old_half(from.x) != old_half(candidate.x) ||
                old_half(from.z) != old_half(candidate.z);
            const auto prior = cells_for_position(candidate, switched);
            const auto actual = cells_for_sweep(from, candidate);
            check(actual.size == prior.size && actual.order == prior.order);
        }
    }
}
}

int main() {
    movement_probe_parity();
    // Check bit-identical source heights for every possible pair, including
    // negative slopes and the signed zero used by the EE multiplier.
    for (unsigned a = 0; a < 256; ++a) for (unsigned b = 0; b < 256; ++b) {
        const auto layer = decode_surface({17, std::uint8_t(a), std::uint8_t(b)});
        const auto same_word = [](float x, float y) {
            return std::bit_cast<std::uint32_t>(x) == std::bit_cast<std::uint32_t>(y);
        };
        check(same_word(layer.start_y, source_height_step(float(a))));
        check(same_word(layer.end_y, source_height_step(float(b))));
        check(same_word(layer.delta, source_height_step(float(int(b) - int(a)))));
    }

    // Local footprint classes from original 0x1A69A8. Each digit is the
    // 3-by-3 half-cell point index (row-major along +Z); order is significant.
    constexpr std::array footprints = {
        "0682", "0671", "1782", "0352", "3685", "3674", "1452",
        "4785", "0341", "068", "082", "682", "062", "064",
        "684", "042", "248", "0682", "0682", "0682", "0682"
    };
    constexpr std::array<unsigned, 4> heights{0, 3, 12, 255};
    for (unsigned tag = 0; tag < 256; ++tag) {
        const Record r{static_cast<std::uint8_t>(tag), 3, 12};
        const auto p = decode_footprint(r);
        const unsigned kind = tag % 32;
        check(r.shape() == kind);
        check(r.collision_category() == (tag / 32) % 4);
        if (kind >= footprints.size()) {
            check(p.count == 0);
            continue;
        }
        const auto *vertices = footprints[kind];
        check(p.count == (vertices[3] == '\0' ? 3 : 4));
        for (unsigned i = 0; i < p.count; ++i) {
            const unsigned id = static_cast<unsigned>(vertices[i] - '0');
            check(p.vertices[i].x == (id % 3) * (kCellSize / 2));
            check(p.vertices[i].z == (id / 3) * (kCellSize / 2));
        }
        for (unsigned lo : heights) for (unsigned hi : heights)
        for (unsigned ix = 0; ix < 5; ++ix) for (unsigned iz = 0; iz < 5; ++iz) {
            const double x = ix / 4.0, z = iz / 4.0;
            const Record desc{static_cast<std::uint8_t>(tag),
                              static_cast<std::uint8_t>(lo), static_cast<std::uint8_t>(hi)};
            const double t = kind == 17 ? 1-x : kind == 18 ? z : kind == 19 ? 1-z : kind == 20 ? x : 1;
            near(decode_surface(desc).height({source_cell_axis(4),source_cell_axis(5)},
                 {static_cast<float>((4+x) * kCellSize), static_cast<float>((5+z) * kCellSize)}),
                 static_cast<float>(-kHeightUnit * ((1-t)*lo + t*hi)));
        }
    }
    // Retail clamps t >= 1 to the end, but extrapolates before t = 0;
    // resulting positive Y is capped at zero.
    const auto ramp = decode_surface({20,3,9});
    near(ramp.height({}, {2 * kCellSize, 0}), -9 * kHeightUnit);
    near(ramp.height({}, {-kCellSize/4, 0}), -1.5f * kHeightUnit);
    near(ramp.height({}, {-kCellSize, 0}), 0);
    std::cout << "PASS field grid structure, footprint order and 67,200 native heights\n";
}
