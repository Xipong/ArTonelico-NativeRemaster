#pragma once

#include "at1_field_collision.hpp"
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
    (void)owner.field({PS2_RAM, kRamSize}, map);
}

inline void point_height(Cpu& c, bool flat_floor) {
    const auto* field = collision::collision_owner().field({PS2_RAM, kRamSize}, c.r[4].w[0]);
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
    const auto* field = collision::collision_owner().field({PS2_RAM, kRamSize}, c.r[4].w[0]);
    const auto* cell = field ? field->cell(c.r[5].sw[0], c.r[6].sw[0]) : nullptr;
    c.r[2].d[0] = !cell || !cell->valid || field->obstructed(*cell, c.r[7].sw[0], c.r[8].sw[0]);
    c.budget -= cell ? 25 + 18 * int(cell->size) : 12;
    c.pc = c.r[31].w[0];
}

} // namespace ps2::at1_field_collision_source
