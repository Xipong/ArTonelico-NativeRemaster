#include "at1_field_collision.hpp"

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

int main() {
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
