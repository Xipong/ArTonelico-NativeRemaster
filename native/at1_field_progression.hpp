#pragma once

#include "ps2/generated.hpp"

namespace ps2::at1_field_progression {

// Bound by the retail AOT transformation. The ordinary field update owns the
// memorial trigger (Event 391); this gate only refuses the competing actor
// action before its animation, inventory change or one-shot consumption.
inline bool defer_soleil_stone_pickup(Cpu &cpu) {
    constexpr unsigned memorial_map = 0x291;
    constexpr unsigned actor_id = 397;
    constexpr unsigned pickup_payload = 0x7fbef8;
    constexpr unsigned flags = 0xd05fc8;
    constexpr unsigned flashback = 390, memorial = 391, assembled = 392;
    if (ld16(0xd088a0) != memorial_map)
        return false;
    const auto actor = cpu.r[4].d[0];
    if (actor < 0x100000 || actor > kRamSize - 0xae || actor % 4 ||
        ld16(static_cast<unsigned>(actor) + 0xac) != actor_id ||
        ld32(static_cast<unsigned>(actor) + 0xa4) != pickup_payload ||
        ld8(flags + flashback * 8) == 0 || ld8(flags + memorial * 8) != 0 ||
        ld8(flags + assembled * 8) != 0)
        return false;
    cpu.r[2].d[0] = 0;
    cpu.pc = cpu.r[31].w[0];
    return true;
}

} // namespace ps2::at1_field_progression
