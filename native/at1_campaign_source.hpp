#pragma once

#include "ps2/cpu.hpp"
#include "ps2/memory.hpp"

namespace ps2::at1_campaign_source {

// On Misha's route the pickup radius reaches beyond the EVD 391 trigger.
// The first Sharing Core craft needs that conversation to select EVD 392.
inline bool memorial_pending(std::uint32_t object) {
    constexpr unsigned history = 0xd05fc8;
    constexpr unsigned soleil_stone = 0x7fbef8;
    return ld32(object + 164) == soleil_stone && ld8(history + 8 * 390) &&
           !ld8(history + 8 * 391) && !ld8(history + 8 * 392);
}

inline bool require_misha(Cpu &c) {
    if (c.r[4].w[0] != 889) return false;
    c.r[4].sd[0] = 2;
    return true;
}

inline std::uint32_t school_condition(std::uint32_t value, std::uint32_t base) {
    return base == 0x74a6c0 && value == 156 ? 162 : value;
}

// Break the inn's priority tie only between the two Install tutorials
// and their shorter follow-ups. The normal search can still skip an absent
// heroine and offer the other scene during the same stay.
inline std::int32_t install_priority(std::int32_t priority, std::uint32_t current,
                                     std::uint32_t candidate) {
    constexpr unsigned events = 0x74ca50;
    if ((current == 859 || current == 860) &&
        (candidate == events + 28 * 954 || candidate == events + 28 * 956))
        return priority + 1;
    return priority;
}

inline std::int32_t event_completion(std::int32_t completed, std::uint32_t address,
                                     std::uint32_t event) {
    constexpr unsigned history = 0xd05fc8;
    // Both Dive Shop conversations can precede the same inn stay. The
    // second conversation must not cancel the first Install tutorial.
    if ((event == 954 && address == history + 8 * 858) ||
        (event == 956 && address == history + 8 * 857)) return 0;
    // A card pack can unlock the Ocarina before Misha asks for it. Give
    // the first-craft handover the same prerequisite as the rest topic
    // (975). An early craft keeps the item for that topic after 973.
    if (event == 974 && address == history + 8 * 975 && !ld8(history + 8 * 973)) return 1;
    if (completed && address == history + 8 * 822 && event >= 818 && event <= 821 &&
            ld32(history + 8 * 823 + 4) != 0xffffffffu)
        return static_cast<std::int8_t>(ld8(history + 8 * 823));
    return completed;
}

inline void remember_talk(std::uint32_t menu) { st16(menu + 8308u, 1); }

// Removing equipment first previews an empty slot, while the actual crystals
// stay in the actor until confirmation. With no socket table, neither their
// flat stats nor their percentage effects belong to the preview.
inline bool inactive_crystal(std::int32_t crystal, std::uint32_t sockets) {
    return crystal < 0 || !sockets;
}

// The combined effect-49 percentage has already been applied to ATK.
// If flat penalties put DEF below zero, subtracting more than 100% of that
// negative value would turn the penalty into a bonus. Keep the retail stat
// floor and integer rounding in the original calculation.
inline void limit_defense_loss(Cpu &c) {
    if (c.r[30].sw[0] > 100) c.r[30].sd[0] = 100;
}

inline bool already_rewarded(Cpu &c) {
    for (unsigned row = 0; row < c.r[21].w[0]; ++row) {
        if (ld16(c.r[19].w[0] + 1036u + 2u * row) == c.r[16].w[0]) {
            c.r[17].sd[0] = static_cast<std::int32_t>(c.r[17].w[0] + 1u);
            return true;
        }
    }
    return false;
}

} // namespace ps2::at1_campaign_source
