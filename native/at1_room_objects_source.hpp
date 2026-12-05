#pragma once

#include "at1_room_objects.hpp"
#include "at1_room_tick_source.hpp"
#include "at1_room_volume_index.hpp"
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

template<class Next>
inline bool skip_to_candidate(Cpu& c, unsigned cursor, unsigned empty_cost, std::uint32_t resume,
                              Next&& next_candidate, unsigned limit = ActiveRoomObjects::slot_count - 1) {
    // The limit identifies the continuation still owned by the caller.
    for (unsigned first = c.r[cursor].w[0]; first < limit; first = c.r[cursor].w[0]) {
        const unsigned present = next_candidate(first);
        const unsigned target = std::min(present, limit);
        if (target == first) break;

        // Skip the vacant slots up to the next existing scheduler boundary.
        // An event can change active membership, so search again after refill.
        const unsigned until_yield = c.budget < 0 ? 1 : unsigned(c.budget) / empty_cost + 1;
        const unsigned skipped = (target - first < until_yield) ? target - first : until_yield;
        const unsigned next = first + skipped;
        set32(c.r[cursor], next);
        set32(c.r[15], next * 4);
        c.budget -= int(skipped * empty_cost);
        if (next == ActiveRoomObjects::slot_count || c.budget >= 0) break;
        if (preempt(c)) {
            c.pc = resume | kUnwind;
            return true;
        }
        // Service may have moved an object or changed the active room. Only
        // then must the next iteration query the index again.
    }
    return false;
}

inline bool skip_outside_actor_support(Cpu& c) {
    // The authored receiver rejects outside the disk's rectangular envelope
    // dilated by A104A8 before it projects onto the volume footprint.
    const auto actor = c.r[20].w[0];
    return skip_to_candidate(c, 16, 7, 0x1b16e0, [&](unsigned first) {
        const auto x = std::bit_cast<float>(ld32(actor + 96));
        const auto z = std::bit_cast<float>(ld32(actor + 104));
        const auto radius = std::bit_cast<float>(ld32(actor + 24));
        const auto margin = std::bit_cast<float>(ld32(0xa104a8));
        return at1_room_volume_index::index.disk({x, z}, radius + margin).next(first);
    }, ActiveRoomObjects::slot_count);
}

inline bool skip_outside_event_cell(Cpu& c) {
    auto fp_status = c.fcr31;
    const auto axis = [&](unsigned reg) {
        return std::bit_cast<int>(fp::cvt_w_s(fp::ee::add(fp_status, c.f[reg], c.f[20])));
    };
    const at1_room_volume_index::motion::CellIndex cell{axis(23), axis(22)};
    return skip_to_candidate(c, 17, 8, 0x1b1794, [&](unsigned first) {
        return at1_room_volume_index::index.cell(cell, 1).next(first);
    }, ActiveRoomObjects::slot_count);
}

inline bool skip_outside_translated_room(Cpu& c) {
    return skip_to_candidate(c, 16, 7, 0x1b1884, [&](unsigned first) {
        // The script receiver evaluates overlap at the translated and original
        // placements. Re-read the extent after each callback or scheduler event.
        using namespace at1_room_geometry;
        const auto& extent = geometry.at(c.r[18].w[0]).extent;
        auto fp_status = c.fcr31;
        const auto shifted = [&](Plane plane, unsigned reg) {
            return std::bit_cast<float>(fp::ee::add(fp_status, c.f[reg], extent.word(plane)));
        };
        const auto& index = at1_room_volume_index::index;
        auto candidates = index.authored_bounds(extent.cells());
        const auto destination = index.authored_bounds({shifted(Plane::Left, 22), shifted(Plane::Near, 21),
                                                       shifted(Plane::Right, 22), shifted(Plane::Far, 21)});
        for (unsigned word = 0; word < candidates.words.size(); ++word) candidates.words[word] |= destination.words[word];
        return candidates.next(first);
    }, ActiveRoomObjects::slot_count);
}

inline bool skip_empty(Cpu& c, unsigned cursor, unsigned empty_cost, std::uint32_t resume) {
    return skip_to_candidate(c, cursor, empty_cost, resume, [](unsigned first) { return active_room_objects.next(first); });
}

inline bool skip_outside_cell(Cpu& c, unsigned stack_offset, std::uint32_t resume) {
    const auto probe = c.r[29].w[0] + stack_offset;
    const at1_room_volume_index::motion::CellIndex cell{std::bit_cast<int>(ld32(probe)), std::bit_cast<int>(ld32(probe + 4))};
    // The interaction predicate tests overlap with the whole cell. Its authored
    // kind, vertical band and activation tests run on the surviving slots.
    return skip_to_candidate(c, 16, 8, resume, [&](unsigned first) {
        return at1_room_volume_index::index.cell(cell, 1).next(first);
    });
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
    at1_room_volume_index::index.rebuild();
    c.budget -= 7 + 10 * int(slots.size()) + count;
    c.pc = c.r[31].w[0];
}

inline void retire() {
    active_room_objects.clear();
    ::at1::field::room_tick = {};
    at1_room_volume_index::index.clear();
}

inline void retire_allocation(std::uint32_t address) {
    if (!at1_room_geometry::geometry.erase(address)) return;
    const auto [first, last] = active_room_objects.memberships(address);
    for (auto it = first; it != last; ++it) {
        at1_room_volume_index::index.erase(it->second);
        ::at1::field::room_tick.erase(it->second);
    }
    active_room_objects.erase(address);
}

inline void retire_timeline() {
    retire();
    at1_room_geometry::geometry.clear();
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
    at1_room_geometry::geometry.state(stream, slots);
    if (stream.loading()) {
        active_room_objects.replace(slots);
        at1_room_tick_source::rebuild();
        at1_room_volume_index::index.rebuild();
    }
}

} // namespace ps2::at1_room_objects_source
