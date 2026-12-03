#pragma once

#include "at1_battle_initiative.hpp"
#include "at1_battle_targets_source.hpp"

namespace ps2::at1_battle_initiative {

inline Timeline &timeline(std::uint32_t queue) { return encounter.require(queue); }

inline void tick(std::uint32_t queue) {
    const auto owner = queue - queue_offset;
    timeline(queue).tick([&](std::int32_t actor) {
        const auto address = at1_battle_targets::resolve(owner, actor);
        return address && std::int16_t(ld16(address + 642)) > 0;
    });
}

// Only retire unresolved ready turns at admission, not while a turn is
// still counting down (an actor may be published before it becomes live).
inline void choose_ready(std::uint32_t queue) {
    const auto owner = queue - queue_offset;
    auto &order = timeline(queue);
    bool retired = false;
    while (order.size() && order.row(0).remaining <= 0 &&
           !at1_battle_targets::resolve(owner, order.row(0).actor)) {
        order.remove(order.row(0).actor, true);
        retired = true;
    }
    if (retired) order.place_icons(true, false);
    order.choose_ready();
}

inline std::int32_t initial_priority(std::uint32_t actor) {
    if (!actor) return 0;
    auto score = std::int32_t(ld32(actor + 72));
    for (unsigned field : {160u, 336u, 424u})
        score = add(score, std::int32_t(ld32(actor + field)));
    const auto hymnos = ld8(actor + 0x8000 + 3047) != 0;
    const auto minimum = std::int16_t(ld16((hymnos ? 0x6f0000 - 5752 : 0x6f0000 - 5912) + 14));
    if (score < minimum) return minimum;
    const auto maximum = std::int16_t(ld16((hymnos && !ld32(actor + 32)
        ? 0x6f0000 - 5832 : 0x6f0000 - 5992) + 14));
    return std::min(score, std::int32_t(maximum));
}

inline void setup_order(std::uint32_t queue) {
    const auto owner = queue - queue_offset;
    timeline(queue).initial_order(
        [owner](std::int32_t actor) { return initial_priority(at1_battle_targets::resolve(owner, actor)); },
        at1_battle_targets::target_random);
}

inline void icon_descriptor(std::uint32_t queue, unsigned row) {
    auto &list = timeline(queue);
    constexpr std::uint32_t descriptor = 0x4a33d8;
    st16(descriptor + 8, std::uint16_t(list.row(row).portrait));
    st32(descriptor + 68, list.displayed_gauge(row));
}
}
