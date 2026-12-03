#pragma once

#include "at1_battle_initiative_source.hpp"

namespace ps2::at1_battle_initiative {

inline Admission &admission(std::uint32_t owner) { return encounter.admission(owner); }

inline void start_admission(std::uint32_t queue) {
    // Both bytes come from the encounter configuration.
    constexpr auto configuration = 0xd05fc8;
    admission(queue - queue_offset).start(!ld8(configuration + 8) || ld8(configuration + 40));
}

inline std::uint32_t interrupt_actor(std::uint32_t owner) {
    // The retail selector 1D354C tests the player side and the special actor
    // mark in slot order over the live roster prefix.
    if (!at1_battle_targets::valid_owner(owner)) return 0;
    const int count = std::clamp(int(std::int16_t(ld16(owner + at1_battle_targets::combatant_count))),
                                 0, int(at1_battle_targets::roster_capacity));
    for (int slot = 0; slot < count; ++slot) {
        const auto actor = at1_battle_targets::combatant_address(owner, slot);
        if (ld8(actor + 35817) && !ld32(actor + 32) && ld8(actor + 35815)) return actor;
    }
    return 0;
}

inline std::uint32_t eligible_interrupt_actor(std::uint32_t owner) {
    const auto actor = encounter.acting(owner);
    if (actor != -1) {
        const auto address = at1_battle_targets::resolve(owner, actor);
        if (address && ld8(address + 0x8000 + 3047)) return 0;
    }
    return interrupt_actor(owner);
}

inline bool show_interrupt(std::uint32_t queue) {
    const auto owner = queue - queue_offset;
    return admission(owner).can_request_interrupt() && eligible_interrupt_actor(owner);
}

inline bool observe_interrupt(std::uint32_t queue) {
    const auto owner = queue - queue_offset;
    auto &gate = admission(owner);
    // Both observations consume the controller's current held mask. An
    // outstanding request already owns the next applicable transition.
    constexpr auto held_input = 0xadea28u, triangle = 0x1000u;
    if (gate.can_request_interrupt() && (ld32(held_input) & triangle) && eligible_interrupt_actor(owner))
        gate.request_interrupt();
    return gate.interrupt_requested();
}

inline std::uint32_t admit_interrupt(std::uint32_t queue) {
    const auto owner = queue - queue_offset;
    return admission(owner).can_admit_interrupt() && timeline(queue).size() < capacity
        ? eligible_interrupt_actor(owner) : 0;
}

inline void schedule_interrupt(std::uint32_t queue, std::uint32_t actor, std::int32_t portrait) {
    auto &order = timeline(queue);
    // The portrait service can yield before this insertion. Recheck both
    // capacity and actor lifetime at the actual mutation boundary.
    if (order.size() >= capacity || !at1_battle_targets::valid_owner(queue - queue_offset)) return;
    const auto owner = queue - queue_offset;
    const auto first = at1_battle_targets::combatant_address(owner, 0);
    if (actor < first || (actor - first) % at1_battle_targets::combatant_stride ||
        (actor - first) / at1_battle_targets::combatant_stride >= at1_battle_targets::roster_capacity ||
        !ld8(actor + 35817)) return;
    order.insert(std::int32_t(ld32(actor + 36)), portrait, 0);
    order.start_forced_icon();
}
}
