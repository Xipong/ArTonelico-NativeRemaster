#pragma once

#include "at1_field_collision.hpp"
#include "at1_guest_source_ram.hpp"
#include "at1_field_support.hpp"
#include "ps2/cpu.hpp"
#include "ps2/memory.hpp"

namespace ps2::at1_field_collision_source {

namespace collision = ::at1::field_grid;

inline void retire(std::uint32_t map) {
    if (map == collision::kActiveField) collision::collision_owner().retire();
}

inline void publish(std::uint32_t map) {
    if (map != collision::kActiveField) return;
    auto& owner = collision::collision_owner();
    owner.reset();
    (void)owner.field(guest_source_ram(), map);
}

inline void point_height(Cpu& c, bool flat_floor) {
    const auto* field = collision::collision_owner().field(guest_source_ram(), c.r[4].w[0]);
    const int x = std::bit_cast<std::int32_t>(fp::cvt_w_s(c.f[12]));
    const int z = std::bit_cast<std::int32_t>(fp::cvt_w_s(c.f[13]));
    const auto* cell = field ? field->cell(x, z) : nullptr;
    float result = 1.0f; // Both retail point queries use 1 outside the field.
    if (cell && cell->valid) {
        result = field->sample_height(*cell, {collision::source_cell_axis(std::bit_cast<float>(c.f[12])),
            collision::source_cell_axis(std::bit_cast<float>(c.f[13]))},
            collision::source_height_step(std::bit_cast<float>(c.f[14])), flat_floor);
    }
    // The remaining EE scheduler still meters work. Charge the call and its
    // visited layers without reproducing the source's instruction-level loop.
    c.budget -= cell ? 58 + (flat_floor ? 50 : 64) * int(cell->size) : 50;
    c.f[0] = std::bit_cast<std::uint32_t>(result);
    c.pc = c.r[31].w[0];
}

inline void obstacle(Cpu& c) {
    const auto* field = collision::collision_owner().field(guest_source_ram(), c.r[4].w[0]);
    const auto* cell = field ? field->cell(c.r[5].sw[0], c.r[6].sw[0]) : nullptr;
    c.r[2].d[0] = !cell || !cell->valid || field->obstructed(*cell, c.r[7].sw[0], c.r[8].sw[0]);
    c.budget -= cell ? 25 + 18 * int(cell->size) : 12;
    c.pc = c.r[31].w[0];
}

inline void support(Cpu& c) {
    const auto* field = collision::collision_owner().field(guest_source_ram(), c.r[4].w[0]);
    const auto actor = c.r[5].w[0], nearer = c.r[6].w[0], farther = c.r[7].w[0];
    const auto read_float = [](std::uint32_t address) { return std::bit_cast<float>(ld32(address)); };
    unsigned visited = 0;
    if (field) {
        const collision::ActorFoot foot{{read_float(actor + 96), read_float(actor + 104)},
                                        read_float(actor + 100), read_float(actor + 24)};
        collision::SupportBands bands{};
        for (unsigned i = 0; i < bands.nearer.size(); ++i) {
            bands.nearer[i] = read_float(nearer + i * 4);
            bands.farther[i] = read_float(farther + i * 4);
        }
        visited = collision::sample_support(*field, foot, bands);
        for (unsigned i = 0; i < bands.nearer.size(); ++i) {
            st32(nearer + i * 4, std::bit_cast<std::uint32_t>(bands.nearer[i]));
            st32(farther + i * 4, std::bit_cast<std::uint32_t>(bands.farther[i]));
        }
    }
    c.budget -= 160 + 88 * int(visited);
    c.pc = c.r[31].w[0];
}

} // namespace ps2::at1_field_collision_source
