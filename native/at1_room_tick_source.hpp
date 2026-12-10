#pragma once

#include "at1_room_objects.hpp"
#include "at1_room_tick.hpp"
#include "at1_room_volume_index.hpp"
#include "ps2/cpu.hpp"
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"

namespace ps2::at1_room_tick_source {

using ::at1::field::active_room_objects;
using ::at1::field::room_tick;
using ::at1::field::RoomSlotMask;
inline constexpr unsigned end = RoomSlotMask::end;

inline bool motion_needed(std::uint32_t object) {
    const auto flags = ld16(object + 48);
    if (flags & 0x100u) return true;
    const auto mode = flags & 0xffu;
    // An inactive mover can still publish its first completion transition.
    return mode < 6 && mode != 4 && !(flags & 0x200u) &&
           static_cast<std::int16_t>(ld16(object + 50)) <= 0;
}

inline bool visual_needed(std::uint32_t object, std::uint64_t flags) {
    const unsigned mode = (flags >> 18) & 15;
    return (mode >= 2 && mode <= 6) ||
           ((mode == 7 || mode == 8) && static_cast<std::int32_t>(ld32(object + 192)) >= 0);
}

inline bool attachment_advances(std::uint32_t object, std::uint32_t attachment) {
    if (!attachment) return false;
    const auto step = static_cast<std::int16_t>(ld16(0x829038u + 20u * ld8(object + 175)));
    const auto progress = static_cast<std::int32_t>(ld32(attachment + 224));
    const auto limit = static_cast<std::int32_t>(ld32(attachment + 228));
    const auto next = static_cast<std::int32_t>(std::uint32_t(progress) + std::uint32_t(step));
    // The original leaves both visual records advancing for a negative step
    // clamped at zero, except when zero is also the upper endpoint.
    const auto clamped = next < 0 ? 0 : std::min(next, limit);
    return clamped != progress || (step != 0 && clamped != limit);
}

inline std::uint32_t ambient_timer(std::uint32_t object) {
    return ld32(object + 212) + 33;
}

inline void refresh_slot(unsigned slot, bool anchor_changed = false) {
    const auto object = active_room_objects.at(slot);
    const auto flags = ld64(object + 176);
    const bool enabled = flags & 0x100u;
    const auto attachment = ld32(object + 160);
    room_tick.attachment_dirty.set(slot, attachment &&
        (anchor_changed || room_tick.attachment_dirty.at(slot)));
    room_tick.enabled.set(slot, enabled);
    room_tick.runnable.set(slot, enabled &&
        (room_tick.attachment_dirty.at(slot) || attachment_advances(object, attachment) ||
         motion_needed(object) || visual_needed(object, flags)));

    const auto kind = static_cast<std::int16_t>(ld16(object + 172));
    const bool ambient = enabled && ld8(0x7ed570u + 40u * std::uint32_t(kind)) == 2;
    room_tick.ambient.set(slot, ambient);
    room_tick.ambient_waiting.set(slot, ambient && ld8(ambient_timer(object)) != 0);
}

inline void changed(std::uint32_t object, bool anchor_changed = false) {
    if (!object) return;
    const auto [first, last] = active_room_objects.memberships(object);
    for (auto it = first; it != last; ++it) refresh_slot(it->second, anchor_changed);
}

inline void rebuild() {
    room_tick = {};
    for (auto slot = active_room_objects.next(0); slot != end; slot = active_room_objects.next(slot + 1)) {
        refresh_slot(slot, true);
    }
}

inline void write_flags(std::uint32_t object, std::uint64_t flags) {
    constexpr std::uint64_t admission = 0x100u | (0xfu << 18);
    const auto previous = ld64(object + 176);
    st64(object + 176, flags);
    if ((previous ^ flags) & admission) changed(object, true);
}

inline void write_anchor(std::uint32_t object, unsigned offset, std::uint32_t word) {
    st32(object + offset, word);
    changed(object, true);
}

inline void write_extent(std::uint32_t object, at1_room_geometry::Plane plane, std::uint32_t word) {
    at1_room_geometry::geometry.set(object, plane, word);
    changed(object, true);
}

inline void restore_extent(std::uint32_t object, std::uint32_t address) {
    at1_room_geometry::geometry.put(object, at1_room_geometry::load_extent(address));
    at1_room_volume_index::index.changed(object);
    changed(object, true);
}

inline void publish_extent(std::uint32_t object) {
    at1_room_volume_index::index.changed(object);
}

inline void restore_source(Cpu& c, std::uint32_t object, unsigned offset) {
    restore_extent(object, c.r[29].w[0] + offset);
}

inline void translate_extent(Cpu& c, std::uint32_t object, std::uint32_t dx, std::uint32_t dz, std::uint32_t dy) {
    at1_room_geometry::translate(object, c.fcr31, dx, dz, dy);
    at1_room_volume_index::index.changed(object);
    changed(object, true);
}

inline void apply_motion(Cpu& c, std::uint32_t object) {
    auto& fp_status = c.fcr31;
    const auto bias = ld32(0xa10360u), cell_scale = ld32(0xa10364u), step_scale = ld32(0xa10368u);
    const auto delta = [&](unsigned axis) {
        return fp::ee::sub(fp_status, ld32(object + 64 + axis), ld32(object + 32 + axis));
    };
    const auto dx = fp::ee::div(fp_status, fp::ee::add(fp_status, delta(0), bias), cell_scale);
    const auto dy = fp::ee::div(fp_status, fp::ee::sub(fp_status, delta(4), bias) ^ fp::kSign, step_scale);
    const auto dz = fp::ee::div(fp_status, fp::ee::add(fp_status, delta(8), bias), cell_scale);
    Reg128 transform;
    ld128(object + 64, transform);
    st128(object + 32, transform);
    translate_extent(c, object, dx, dz, dy);
}

inline void write_attachment_progress(std::uint32_t attachment, unsigned offset, std::uint32_t word) {
    st32(attachment + offset, word);
    for (auto slot = active_room_objects.next(0); slot != end; slot = active_room_objects.next(slot + 1)) {
        const auto object = active_room_objects.at(slot);
        if (ld32(object + 160) == attachment) refresh_slot(slot);
    }
}

inline void write_ambient_timer(std::uint32_t address, std::uint8_t value) {
    st8(address, value);
    for (auto slot = room_tick.ambient.next(0); slot != end; slot = room_tick.ambient.next(slot + 1)) {
        if (ambient_timer(active_room_objects.at(slot)) == address) {
            room_tick.ambient_waiting.set(slot, value != 0);
        }
    }
}

inline bool start_attachment(std::uint32_t object) {
    const auto attachment = ld32(object + 160);
    if (!attachment) return false;
    bool dirty = false;
    const auto [first, last] = active_room_objects.memberships(object);
    for (auto it = first; it != last; ++it) {
        const auto slot = it->second;
        dirty |= room_tick.attachment_dirty.at(slot);
        room_tick.attachment_dirty.set(slot, false);
    }
    return dirty || attachment_advances(object, attachment);
}

inline bool admit_motion(Cpu& c, std::uint32_t object) {
    if (motion_needed(object)) return true;
    constexpr std::array idle{39, 40, 38, 50, 48, 37, 31};
    constexpr std::array completed{5, 5, 5, 5, 4, 5, 0};
    const auto mode = ld8(object + 48);
    if (mode >= idle.size()) {
        c.budget -= 19;
    } else {
        const bool ended = static_cast<std::int16_t>(ld16(object + 50)) <= 0;
        c.budget -= idle[mode] + (ended ? completed[mode] : 0);
    }
    return false;
}

inline bool admit_visual(Cpu& c, std::uint32_t object, std::uint64_t flags) {
    if (visual_needed(object, flags)) return true;
    const unsigned mode = (flags >> 18) & 15;
    c.budget -= mode >= 11 ? 6 : (mode == 7 || mode == 8 ? 14 : 12);
    return false;
}

// The remaining EE caller can still suspend. Advance its slot cursor to the
// first legacy scheduling boundary and search again if another task ran.
template<class Cost, class Skipped>
inline bool seek(Cpu& c, const RoomSlotMask& eligible, std::uint32_t resume, Cost cost, Skipped skipped) {
    for (;;) {
        auto first = c.r[16].w[0];
        const auto target = eligible.next(first);
        if (first == target) return false;
        auto last = target;
        if (cost(first, target) > c.budget) {
            auto low = first + 1;
            while (low < last) {
                const auto middle = (low + last) / 2;
                if (cost(first, middle) > c.budget) last = middle;
                else low = middle + 1;
            }
        }
        c.budget -= cost(first, last);
        skipped(first, last);
        set32(c.r[16], last);
        if (last == end) return false;
        if (c.budget < 0 && preempt(c)) {
            c.pc = resume | kUnwind;
            return true;
        }
    }
}

inline bool seek_update(Cpu& c) {
    return seek(c, room_tick.runnable, 0x1b0dfcu, [](unsigned from, unsigned to) {
        const auto occupied = active_room_objects.occupied().count(from, to);
        const auto enabled = room_tick.enabled.count(from, to);
        // The dormant gate published nothing. An idle enabled object also
        // paid for the normal no-motion, unattached and static visual path.
        return int(7 * (to - from) + 31 * occupied + 45 * enabled);
    }, [](unsigned, unsigned) {});
}

inline void record_ambient(Cpu& c, unsigned from, unsigned to) {
    if (const auto occupied = active_room_objects.occupied().extent(from, to)) {
        set32(c.r[12], occupied - 1);
    }
    if (const auto eligible = room_tick.ambient.extent(from, to)) {
        set32(c.r[8], 1);
        set32(c.r[21], ambient_timer(active_room_objects.at(eligible - 1)));
    }
}

inline bool seek_ambient(Cpu& c) {
    return seek(c, room_tick.ambient_waiting, 0x1b0e60u, [](unsigned from, unsigned to) {
        const auto occupied = active_room_objects.occupied().count(from, to);
        const auto enabled = room_tick.enabled.count(from, to);
        const auto ambient = room_tick.ambient.count(from, to);
        return int(7 * (to - from) + 7 * occupied + 5 * enabled + 6 * ambient);
    }, [&c](unsigned from, unsigned to) { record_ambient(c, from, to); });
}

inline bool advance_ambient(unsigned slot, int& budget) {
    const auto address = ambient_timer(active_room_objects.at(slot));
    const auto value = ld8(address);
    budget -= 25;
    if (!value) {
        room_tick.ambient_waiting.set(slot, false);
        return false;
    }
    const auto incremented = static_cast<std::uint8_t>(value + 1u);
    if (incremented == 127 || incremented == 0) write_ambient_timer(address, 0);
    else st8(address, incremented);
    budget -= 8 + (incremented == 127 ? 1 : 0);
    return true;
}

inline bool admit_attachment(Cpu& c, std::uint32_t object) {
    if (start_attachment(object)) return true;
    c.budget -= 12;
    return false;
}

inline void save_object(Cpu& c, unsigned offset, std::uint32_t object) {
    st32(c.r[29].w[0] + offset, object);
}

inline void changed_after_call(Cpu& c, unsigned offset) {
    changed(ld32(c.r[29].w[0] + offset));
}

// Keep the real update, RNG and playback calls and their return addresses in
// the decoder. Each selected back edge is also the original scheduling point.
inline std::uint32_t next_update(Cpu& c) {
    if (seek_update(c)) return 0;
    const auto slot = c.r[16].w[0];
    if (slot == end) return 0x1b0e20;
    set32(c.r[4], active_room_objects.at(slot));
    save_object(c, 56, c.r[4].w[0]);
    set32(c.r[16], slot + 1);
    c.budget -= 4;
    return 0x1b0e0c;
}

inline std::uint32_t next_ambient(Cpu& c) {
    if (seek_ambient(c)) return 0;
    const auto slot = c.r[16].w[0];
    if (slot < end) {
        record_ambient(c, slot, slot + 1);
        if (advance_ambient(slot, c.budget)) set32(c.r[7], 1);
        set32(c.r[16], slot + 1);
        if (slot + 1 < end) return 0x1b0e60;
    }
    c.budget -= 2;
    if (!c.r[8].w[0]) {
        c.r[16].d[0] = ld64(c.r[29].w[0]);
        return 0x1b0fa0;
    }
    c.budget -= 2;
    if (c.r[7].w[0]) return 0x1b0f9c;
    set32(c.r[16], c.r[12].w[0] + 1);
    c.budget -= 6;
    return 0x1b0f10;
}

inline std::uint32_t ambient_candidate(Cpu& c) {
    const auto rng = static_cast<std::int32_t>(c.r[2].w[0]) >> 8;
    const auto slot = static_cast<unsigned>(rng % static_cast<int>(c.r[16].w[0]));
    const auto object = active_room_objects.at(slot);
    c.budget -= 10 + (object ? 6 : 0) + (room_tick.enabled.at(slot) ? 6 : 0);
    if (!room_tick.ambient.at(slot)) return 0x1b0f10;
    // The last eligible slot owns the cooldown regardless of the RNG result.
    const auto timer = c.r[21].w[0];
    write_ambient_timer(timer, static_cast<std::uint8_t>(ld8(timer) + 1u));
    set32(c.r[5], object + 32);
    set32(c.r[4], 144);
    c.budget -= 9;
    return 0x1b0f94;
}

} // namespace ps2::at1_room_tick_source
