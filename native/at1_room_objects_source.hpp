#pragma once

#include "at1_room_objects.hpp"
#include "at1_room_tick_source.hpp"
#include "ps2/cpu.hpp"
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"
#include "ps2/state.hpp"

namespace ps2::at1_room_objects_source {

using ::at1::field::ActiveRoomObjects;
using ::at1::field::active_room_objects;

inline std::uint32_t slot(unsigned index) { return active_room_objects.at(index); }

// The still-recompiled branches keep their scratch registers for live caller
// continuations. The addresses below decode an original slot number without
// accessing the former guest array.
inline std::uint32_t slot_from_base(std::uint32_t base) {
    return slot((base - 0x00D11E20u) / 4);
}

inline std::uint32_t slot_from_alias(std::uint32_t alias) {
    return slot((alias - 0x00D13E90u) / 4);
}

inline bool skip_empty(Cpu& c, unsigned cursor, unsigned empty_cost, std::uint32_t resume) {
    // Let the recompiled loop take its own exit when no more entries are
    // present. That exit can publish flags or return accumulated results.
    constexpr unsigned last = ActiveRoomObjects::slot_count - 1;
    for (unsigned first = c.r[cursor].w[0]; first < last; first = c.r[cursor].w[0]) {
        const unsigned present = active_room_objects.next(first);
        const unsigned target = present < last ? present : last;
        if (target == first) break;

        // Skip the vacant slots up to the next existing scheduler boundary.
        // An event can change active membership, so search again after refill.
        const unsigned until_yield = c.budget < 0 ? 1 : unsigned(c.budget) / empty_cost + 1;
        const unsigned skipped = (target - first < until_yield) ? target - first : until_yield;
        const unsigned next = first + skipped;
        set32(c.r[cursor], next);
        set32(c.r[15], next * 4);
        c.budget -= int(skipped * empty_cost);
        if (c.budget < 0 && preempt(c)) {
            c.pc = resume | kUnwind;
            return true;
        }
    }
    return false;
}

inline void publish(Cpu& c) {
    ActiveRoomObjects::Slots slots{};
    int count = 0;
    for (unsigned i = 0; i < slots.size(); ++i) {
        slots[i] = ld32(c.r[4].w[0] + 4 + i * 4);
        count += slots[i] != 0;
    }
    active_room_objects.replace(slots);
    at1_room_tick_source::rebuild();
    c.budget -= 7 + 10 * int(slots.size()) + count;
    c.pc = c.r[31].w[0];
}

inline void retire() {
    active_room_objects.clear();
    ::at1::field::room_tick = {};
}

inline void clear(Cpu& c) {
    retire();
    c.budget -= 6 + 9 * int(ActiveRoomObjects::slot_count);
    c.pc = c.r[31].w[0];
}

inline void reset(Cpu& c) {
    retire();
    c.budget -= 7 * int(ActiveRoomObjects::slot_count);
}

inline void reverse_lookup(Cpu& c) {
    const auto result = active_room_objects.find(c.r[4].w[0]);
    set32(c.r[2], static_cast<std::uint32_t>(result));
    c.budget -= result < 0 ? 8 + 8 * int(ActiveRoomObjects::slot_count) : 11 + 8 * result;
    c.pc = c.r[31].w[0];
}

inline void state(state::Stream& stream) {
    stream.tag("roomobjs");
    auto slots = active_room_objects.slots();
    stream.pod(slots);
    if (stream.loading()) {
        for (auto object : slots) {
            if (object && ((object & 15u) || object > kRamSize - 624)) {
                throw std::runtime_error("invalid active room object in checkpoint");
            }
        }
        active_room_objects.replace(slots);
        at1_room_tick_source::rebuild();
    }
}

} // namespace ps2::at1_room_objects_source
