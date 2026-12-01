#pragma once

#include "ps2/generated.hpp"

#include <bit>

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

// Two original installation scenes: 954/956 are the first lesson, and
// 859/860 are the other heroine's follow-up. Pending introductory dialogue
// must not allow the follow-up to run before the first lesson.
inline bool defer_story_event(Cpu &cpu) {
    constexpr unsigned craft = 5, rest_install = 32;
    const auto event = cpu.r[4].d[0];
    const auto reason = cpu.r[5].d[0];
    const bool early_ocarina = event == 974 && reason == craft && !event_completed(973);
    const bool early_install = reason == rest_install &&
        ((event == 859 && event_completed(955) && !event_completed(956)) ||
         (event == 860 && event_completed(953) && !event_completed(954)));
    if (!early_ocarina && !early_install)
        return false;
    cpu.r[2].d[0] = 0;
    cpu.pc = cpu.r[31].w[0];
    return true;
}

// The original first lesson already excludes the *other first introduction*
// and requires its own. Ignore only the negative clause about the other
// heroine's follow-up introduction, and only while that follow-up is pending.
inline bool allow_first_install_condition(Cpu &cpu) {
    if (cpu.r[31].d[0] != 0x196f74 || cpu.r[5].d[0] != 2 || cpu.r[7].d[0] != 32 ||
        cpu.r[6].d[0] != cpu.r[29].d[0] || cpu.r[6].d[0] > kRamSize - 4)
        return false;
    const auto list = cpu.r[4].d[0];
    const auto owns = [list](unsigned start) {
        return list >= start && list <= start + 3 * 0x38 && (list - start) % 0x38 == 0;
    };
    if (!((owns(0x74c2f0) && !event_completed(860)) ||
          (owns(0x74c480) && !event_completed(859))))
        return false;
    st32(cpu.r[6].w[0], 1);  // The matcher’s local success flag, never a save flag.
    cpu.r[2].d[0] = 4;       // Continue after the original two-word clause.
    cpu.pc = cpu.r[31].w[0];
    return true;
}

// EVD 81 uses a keep-position warp from the lab room to a different
// collision grid. Validate after the destination grid has been installed but
// before the original placement. Use the same room-to-room return as the
// authored exit, only when carrying coordinates would land on a solid cell.
inline void repair_tenba_return(Cpu &cpu) {
    constexpr unsigned grid = 0xd088a0, exit = 0x7f46d0, map = 260;
    const auto stack = cpu.r[29].d[0];
    const auto stream = cpu.r[19].d[0];
    constexpr unsigned command_index = 277;
    constexpr unsigned signature[] = {
        0x7ffff0b3, 8, 0x7ffff0a7, 0x7ffff092, map, 0x7ffff084, 185, 385, 0,
    };
    constexpr unsigned start = 4 * (command_index - 3);
    if (stack < 0x100000 || stack > kRamSize - 32 || stack % 8 ||
        ld64(static_cast<unsigned>(stack)) != 0x193570 ||
        cpu.r[20].d[0] != command_index || stream < 0x100000 || stream % 4 ||
        stream > kRamSize - start - sizeof(signature) || ld16(grid) != map || ld32(exit) != map)
        return;
    for (unsigned i = 0; i < sizeof(signature) / sizeof(*signature); ++i)
        if (ld32(static_cast<unsigned>(stream) + start + 4*i) != signature[i]) return;

    const unsigned width = ld8(grid + 2), depth = ld8(grid + 3);
    const auto cells = ld32(grid + 12);
    if (!width || !depth || cells < 0x100000 || cells % 4 || cells > kRamSize - 8 * width * depth)
        return;
    // Refuse ambiguous layers, ramps and partial cells. Both the stranded
    // positions and the authored landing are full, single-layer cells.
    const auto flat_cell = [=](float x, float z, unsigned category, bool at_ground) {
        if (!(x >= 0 && x < width && z >= 0 && z < depth)) return false;
        const auto cell = cells + 8 * (static_cast<unsigned>(z) * width + static_cast<unsigned>(x));
        if (ld8(cell) != 1) return false;
        const auto rec = ld32(cell + 4);
        return rec >= 0x100000 && rec <= kRamSize - 3 && ld8(rec) == (category << 5) &&
               (!at_ground || ld8(rec + 2) == 0);
    };
    const auto x = std::bit_cast<float>(cpu.f[20]), z = std::bit_cast<float>(cpu.f[21]);
    const auto return_x = ld32(exit + 4), return_z = ld32(exit + 8);
    if (flat_cell(x, z, 2, false) &&
        flat_cell(std::bit_cast<float>(return_x), std::bit_cast<float>(return_z), 0, true)) {
        cpu.f[20] = return_x;
        cpu.f[21] = return_z;
        cpu.f[22] = ld32(exit + 12);
    }
}

} // namespace ps2::at1_field_progression
