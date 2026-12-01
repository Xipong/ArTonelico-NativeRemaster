#pragma once

#include "ps2/generated.hpp"

namespace ps2::at1_field_progression {

inline bool event_completed(unsigned event) {
    return ld8(0xd05fc8 + event * 8) != 0;
}

// Bound by the retail AOT transformation. The ordinary field update owns the
// memorial trigger (Event 391); this gate only refuses the competing actor
// action before its animation, inventory change or one-shot consumption.
inline bool defer_soleil_stone_pickup(Cpu &cpu) {
    constexpr unsigned memorial_map = 0x291;
    constexpr unsigned actor_id = 397;
    constexpr unsigned pickup_payload = 0x7fbef8;
    constexpr unsigned flashback = 390, memorial = 391, assembled = 392;
    if (ld16(0xd088a0) != memorial_map)
        return false;
    const auto actor = cpu.r[4].d[0];
    if (actor < 0x100000 || actor > kRamSize - 0xae || actor % 4 ||
        ld16(static_cast<unsigned>(actor) + 0xac) != actor_id ||
        ld32(static_cast<unsigned>(actor) + 0xa4) != pickup_payload ||
        !event_completed(flashback) || event_completed(memorial) ||
        event_completed(assembled))
        return false;
    cpu.r[2].d[0] = 0;
    cpu.pc = cpu.r[31].w[0];
    return true;
}

// Do not dispatch the immediate craft handoff before Misha's request. The
// crafted item still goes into inventory. Original rest row 59 checks EVD 973
// and actual inventory and dispatches EVD 975 for a previously crafted item.
inline bool defer_ocarina_craft_event(Cpu &cpu) {
    if (cpu.r[4].d[0] != 974 || cpu.r[5].d[0] != 5 || event_completed(973))
        return false;
    cpu.r[2].d[0] = 0;
    cpu.pc = cpu.r[31].w[0];
    return true;
}

} // namespace ps2::at1_field_progression
