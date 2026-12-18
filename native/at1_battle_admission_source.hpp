#pragma once

#include "at1_battle_initiative_source.hpp"

namespace ps2::at1_battle_initiative {

inline Admission &admission(std::uint32_t owner) { return encounter.admission(owner); }

inline void start_admission(std::uint32_t queue) {
    timeline(queue).clear_gauge();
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

inline std::uint64_t interrupt_identity(std::uint32_t queue, std::uint32_t actor) {
    const auto id = ld32(actor + 36);
    const auto generation = at1_battle_targets::effect_incarnation(queue - queue_offset, id);
    // Explicit IDs outside the scheduler have no generation: require their
    // slot as well as their ID. Neither form aliases a legacy bare pointer.
    return (std::uint64_t(generation ? generation : actor) << 32) | id;
}

inline void remember_interrupt(Cpu &c) {
    // The portrait call preserves all 64 bits of s0. Its argument remains
    // the original actor pointer in v0, not this continuation identity.
    c.r[16].d[0] = interrupt_identity(c.r[17].w[0], c.r[2].w[0]);
}

inline void schedule_interrupt(std::uint32_t queue, std::uint64_t selected, std::int32_t portrait) {
    // The portrait service can yield. Follow a moved singer, never a new
    // occupant of the same slot or a newly registered owner of the same ID.
    const auto actor = admit_interrupt(queue);
    if (!actor || interrupt_identity(queue, actor) != selected) return;
    const auto id = std::int32_t(selected);
    if (id < 0) return;
    auto &order = timeline(queue);
    order.insert(id, portrait, 0);
    order.start_forced_icon();
}

inline void script_flag(Cpu &c, bool interrupt) {
    set32(c.r[11], ld32(battle_pointer));
    set32(c.r[12], c.r[5].w[0] + (c.r[6].w[0] << 2));
    auto &gate = admission(c.r[11].w[0]);
    const bool enabled = ld8(c.r[12].w[0] + 4) & 1;
    if (interrupt) gate.allow_interrupt(enabled);
    else gate.show_initiative(enabled);
}
inline void show_initiative(unsigned owner, bool enabled) { admission(owner).show_initiative(enabled); }
inline void song(unsigned owner, bool enabled) { admission(owner).set_song_action(enabled); }
inline void allow(unsigned owner, bool enabled) { admission(owner).allow_interrupt(enabled); }
inline bool singing(unsigned owner) { return admission(owner).song_action(); }
inline bool visible(unsigned queue) { return admission(queue - queue_offset).initiative_visible(); }
inline void finish_admission(unsigned queue) { admission(queue - queue_offset).finish_admission(); }
inline void reset(unsigned queue) { timeline(queue).reset(); }
inline void advance_icons(unsigned queue) { timeline(queue).advance_icons(); }

// Draw through the original services. The cursor and each return PC remain
// serializable even if either widget call yields in the middle of the strip.
inline unsigned draw_icon(Cpu &c) {
    const auto queue = c.r[16].w[0], index = c.r[17].w[0];
    auto &order = timeline(queue);
    if (index >= order.size()) return 0x1e6e44;
    icon_descriptor(queue, index);
    const auto &icon = order.row(index).icon;
    if (std::int8_t(icon.alternate)) {
        set32(c.r[5], 267u - icon.x);
        set32(c.r[6], icon.y + 16u);
        set32(c.r[4], queue + 848);
        c.budget -= 5;
        return 0x1e6df8;
    }
    set32(c.r[6], 267u - icon.x);
    set32(c.r[7], icon.y + 16u);
    c.r[4].d[0] = c.r[19].d[0];
    c.r[5].d[0] = 0x004a0000u;
    c.budget -= 8;
    return 0x1e6e28;
}

inline void first_icon(Cpu &c) { c.r[17].d[0] = 0; }
inline unsigned next_icon(Cpu &c) {
    set32(c.r[17], c.r[17].w[0] + 1);
    return c.r[17].w[0] < timeline(c.r[16].w[0]).size() ? 0x1e6d50 : 0x1e6e44;
}

inline unsigned prompt(unsigned queue) { return show_interrupt(queue) ? 0x1e6e98 : 0x1e6eb0; }
inline unsigned portrait(Cpu &c) {
    set32(c.r[2], admit_interrupt(c.r[17].w[0]));
    return c.r[2].w[0] ? 0x1e7660 : 0x1e768c;
}
inline unsigned admit_turn(unsigned queue) {
    choose_ready(queue);
    auto &order = timeline(queue);
    if (order.acting() >= 0) {
        order.place_icons(false, false);
        return 0x1e76f8;
    }
    tick(queue);
    return 0x1e76c8;
}

inline void insert(Cpu &c) {
    c.r[2].d[0] = timeline(c.r[4].w[0]).insert(c.r[5].sw[0], c.r[6].sw[0], c.r[7].sw[0]);
}
inline void remove(Cpu &c, bool keep_icon_positions) { c.r[2].sd[0] = timeline(c.r[4].w[0]).remove(c.r[5].sw[0], keep_icon_positions); }
inline void rename(Cpu &c) { c.r[2].sd[0] = timeline(c.r[4].w[0]).rename(c.r[5].sw[0], c.r[6].sw[0]); }
inline void get_actor(Cpu &c) { c.r[2].sd[0] = timeline(c.r[4].w[0]).acting(); }
inline void force(Cpu &c) { timeline(c.r[4].w[0]).force(c.r[5].sw[0]); }
inline void retime(Cpu &c, bool relative) {
    c.r[2].sd[0] = timeline(c.r[4].w[0]).retime(c.r[5].sw[0], c.r[6].sw[0], relative);
}
inline void get_time(Cpu &c) { c.r[2].sd[0] = timeline(c.r[4].w[0]).time(c.r[5].sw[0]); }
inline void observe(Cpu &c) { c.r[2].d[0] = observe_interrupt(c.r[4].w[0]); }
inline void complete(Cpu &c) { timeline(c.r[4].w[0]).complete(c.r[5].sw[0]); }
inline void actions(Cpu &c) { c.r[2].sd[0] = timeline(c.r[4].w[0]).actions(c.r[5].sw[0]); }
inline void place(Cpu &c, bool inset) { timeline(c.r[4].w[0]).place_icons(inset, c.r[5].d[0] != 0); }
inline void start_forced_icon(unsigned queue) { timeline(queue).start_forced_icon(); }
inline void preview(Cpu &c) { timeline(c.r[4].w[0]).preview(c.r[5].sw[0]); }
inline void mark(Cpu &c) { timeline(c.r[4].w[0]).mark(c.r[5].sw[0]); }
inline void clear_marks(unsigned queue) { timeline(queue).clear_marks(); }
}
