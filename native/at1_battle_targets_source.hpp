#pragma once

#include "at1_battle_targets.hpp"
#include "at1_battle_initiative.hpp"
#include "ps2/fpu.hpp"
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"

namespace ps2::at1_battle_targets {

inline constexpr std::uint32_t battle_pointer = 0x863dd0;
inline constexpr std::uint32_t combatants_offset = 0xdfee0;
inline constexpr std::uint32_t combatant_stride = 35904;
inline constexpr std::uint32_t combatant_count = 0x1a98a0;
inline constexpr std::uint32_t battle_size = 0x1b3c40;

inline bool valid_owner(std::uint32_t address) {
    return address >= 0x100000 && !(address & 15u) && address <= kRamSize - battle_size;
}

inline void begin(std::uint32_t address) {
    if (!valid_owner(address)) throw std::runtime_error("invalid battle allocation");
    encounter.begin(address);
}

inline std::uint32_t combatant_address(std::uint32_t owner, unsigned slot) {
    return owner + combatants_offset + combatant_stride * slot;
}

inline bool valid_combatant_address(std::uint32_t owner, std::uint32_t address) {
    if (!valid_owner(owner)) return false;
    const auto first = combatant_address(owner, 0);
    if (address < first) return false;
    const auto offset = address - first;
    return offset % combatant_stride == 0 && offset / combatant_stride < roster_capacity;
}

// Model existence is a live battle roster property. The target plan stores
// IDs and resolves them at effect consumption, including after KO/removal.
inline std::uint32_t resolve(std::uint32_t owner, int id) {
    if (!valid_owner(owner) || id < 0) return 0;
    for (unsigned slot = 0; slot < roster_capacity; ++slot) {
        const auto address = combatant_address(owner, slot);
        if (ld8(address + 35817) && ld32(address + 36) == unsigned(id)) return address;
    }
    return 0;
}

// Dense roster removal can move a live actor while a nested battle action is
// running. The effect scheduler's 23 rows are keyed by instance ID.
inline std::uint32_t current_actor(std::uint32_t owner, int id, std::uint32_t previous) {
    if (id < 0) return 0;
    if (previous && ld8(previous + 35817) && ld32(previous + 36) == unsigned(id))
        return previous;
    return resolve(owner, id);
}

inline constexpr std::uint32_t effect_rows_offset = 0xcd920;
inline constexpr unsigned effect_row_stride = 2768;

// The retail row ends with byte 2765 and two alignment bytes. A new owner
// of an existing row ID must be distinguishable even when its roster slot,
// species, and model address are all reused. The counter survives dense
// movement and is part of guest RAM in a suspended action.
inline std::uint32_t effect_incarnation_address(std::uint32_t owner, unsigned id) {
    return owner + effect_rows_offset + effect_row_stride * id + 2766;
}

inline unsigned effect_incarnation(std::uint32_t owner, unsigned id) {
    // The explicit-ID registrar accepts IDs outside the effect scheduler.
    // Zero keeps their existing pointer/ID semantics without indexing a row.
    return id < roster_capacity ? 1u + ld16(effect_incarnation_address(owner, id)) : 0u;
}

inline void assign_combatant_id(std::uint32_t actor, unsigned id) {
    if (id < roster_capacity && ld32(actor + 36) != id) {
        const auto stamp = effect_incarnation_address(ld32(battle_pointer), id);
        st16(stamp, std::uint16_t(ld16(stamp) + 1u));
    }
    st32(actor + 36, id);
}

inline std::uint64_t retain_effect_source(std::uint32_t actor) {
    const auto id = ld32(actor + 36);
    if (id >= roster_capacity) return actor;
    const auto epoch = ld16(effect_incarnation_address(ld32(battle_pointer), id));
    return (1ull << 63) | (std::uint64_t(epoch) << 32) | (id << 24) |
           (ld32(actor + 32) << 16) | ld16(actor + 598);
}

inline void final_effect_source(Cpu& cpu) {
    const auto saved = cpu.r[23].d[0];
    auto actor = cpu.r[23].w[0]; // Untagged addresses come from earlier checkpoints.
    if (saved >> 63) {
        const auto owner = ld32(battle_pointer);
        const auto id = (saved >> 24) & 0xffu;
        const auto epoch = std::uint16_t(saved >> 32);
        actor = ld16(effect_incarnation_address(owner, id)) == epoch ? resolve(owner, id) : 0;
    }
    cpu.r[6].sd[0] = std::int16_t(actor ? ld16(actor + 598) : saved);
    cpu.r[5].sd[0] = std::int32_t(actor ? ld32(actor + 32) : (saved >> 16) & 0xffu);
}

inline std::uint32_t effect_recipient(std::uint32_t lane, std::uint32_t previous) {
    const auto owner = ld32(battle_pointer);
    const auto id = (lane - (owner + effect_rows_offset)) / effect_row_stride;
    return current_actor(owner, id, previous);
}

inline Combatant read_combatant(std::uint32_t address) {
    return {
        Id(ld16(address + 36)), std::int32_t(ld32(address + 32)), ld8(address + 35815),
        ld8(address + 35792) != 0, ld8(address + 35793) != 0,
        fp::key(ld32(address + 512)), fp::key(ld32(address + 520)),
    };
}

inline unsigned build(std::uint32_t guest_plan, int mode, std::uint32_t actor_address) {
    // A delayed effect may outlive its target plan or the author allocation.
    // Never use a stale plan to clear another encounter's live selection.
    if (!encounter.find(guest_plan)) return 0;
    auto &plan = encounter.require(guest_plan);
    const auto owner = guest_plan - guest_plan_offset;
    if (mode < 0 || mode > int(Scope::authored_opponents) ||
        !valid_combatant_address(owner, actor_address) ||
        std::int32_t(ld32(actor_address + 36)) < 0) {
        plan.clear();
        return 0;
    }
    std::array<Combatant, roster_capacity> roster{};
    const auto end = std::clamp(int(std::int16_t(ld16(owner + combatant_count))), 0, int(roster_capacity));
    int count = 0;
    for (; count < end; ++count) {
        const auto address = combatant_address(owner, unsigned(count));
        if (std::int32_t(ld32(address + 36)) < 0) break;
        roster[count] = read_combatant(address);
    }
    return plan.build(read_combatant(actor_address), Scope(mode),
                      std::span(roster.data(), unsigned(count)));
}

inline unsigned build_current(std::uint32_t guest_plan, int mode) {
    const auto owner = guest_plan - guest_plan_offset;
    const auto actor = valid_owner(owner) ? resolve(owner, at1_battle_initiative::encounter.acting(owner)) : 0;
    return build(guest_plan, mode, actor);
}

inline std::uint32_t next(std::uint32_t guest_plan, std::uint32_t cursor_address) {
    const auto *plan = encounter.find(guest_plan);
    if (!plan || !cursor_address) return 0;
    const auto cursor = ld32(cursor_address);
    if (cursor >= plan->committed().size()) return 0;
    st32(cursor_address, cursor + 1);
    return resolve(guest_plan - guest_plan_offset, plan->committed_at(cursor));
}

inline int authored_mode(int authored) {
    constexpr int modes[] = {9, 0, 1, 2, 3, 4, 5, 6, 7, 8};
    return authored >= 0 && authored < int(std::size(modes)) ? modes[authored] : -1;
}

inline unsigned automatic_team_mask(std::uint32_t actor, int mode) {
    if (!actor || (mode != 0 && mode != 1 && mode != 2 && mode != 3 && mode != 9)) return 0;
    const bool enemy_actor = ld32(actor + 32) != 0;
    const bool opponent = mode == 0 || mode == 2;
    return enemy_actor != opponent ? 32u : 16u;
}

inline bool automatic_target_eligible(std::uint32_t actor) {
    // Mask A885 requires participation and eligibility for targeting, then
    // excludes four independent actor statuses.
    constexpr std::array<unsigned, 4> excluded_statuses{3027, 3029, 3030, 3031};
    return actor && ld8(actor + 35792) && ld8(actor + 35793) &&
        std::none_of(excluded_statuses.begin(), excluded_statuses.end(),
                     [&](unsigned offset) { return ld8(actor + 0x8000 + offset); });
}

inline std::uint32_t target_random() {
    // The shared stream stays with its current owner, including intervening
    // draws by status effects. 3D5F00 updates this same 64-bit LCG state.
    const auto seed = ld32(0x8fb7f8) + 168;
    const auto next_seed = ld64(seed) * ld64(0xa75fc0) + 1;
    st64(seed, next_seed);
    return (next_seed >> 32) & 0x7fffffffu;
}

inline void choose_random(std::uint32_t guest_plan, bool filtered) {
    auto &plan = encounter.require(guest_plan);
    std::array<Id, roster_capacity> eligible{};
    unsigned count = 0;
    for (Id id : plan.ordered(Order::ascending_x)) {
        if (!filtered || automatic_target_eligible(resolve(guest_plan - guest_plan_offset, id)))
            eligible[count++] = id;
    }
    if (!count) return;
    const auto id = eligible[(target_random() >> 8) % count];
    if (id >= 0) plan.append(id);
}

// A nested effect may compact the roster or reuse an ID. Retain the
// incarnation of the actor and only the side of the finishing-blow target.
inline void remember_action(Cpu& c) {
    set32(c.r[20], ld32(c.r[18].w[0] + 36));
    c.r[20].w[1] = effect_incarnation(c.r[19].w[0], c.r[20].w[0]);
    if (c.r[21].w[0]) set32(c.r[21], 1u + (ld32(c.r[21].w[0] + 32) == 1));
}

inline bool resume_action(Cpu& c) {
    const auto battle = c.r[19].w[0];
    auto& id = c.r[20];
    // Older checkpoints still carry the retail -1 sentinel.
    if (id.sw[0] < 0) id.sd[0] = at1_battle_initiative::encounter.acting(battle);
    if (id.w[1] && id.w[1] != effect_incarnation(battle, id.w[0])) return false;
    set32(c.r[18], current_actor(battle, id.sw[0], c.r[18].w[0]));
    if (!c.r[18].w[0]) return false;
    set32(c.r[15], ld32(c.r[18].w[0] + 32));
    return true;
}

inline unsigned target_side(unsigned actor) { return actor <= 2 ? actor - 1 : ld32(actor + 32); }

inline void retain_source(Cpu& c) {
    if (c.r[23].w[0]) c.r[23].d[0] = retain_effect_source(c.r[23].w[0]);
}

inline bool reacquire(Cpu& c, unsigned actor, unsigned lane, bool restore_result) {
    set32(c.r[actor], effect_recipient(lane, c.r[actor].w[0]));
    if (c.r[actor].w[0]) return true;
    if (restore_result) c.r[2].d[0] = c.r[20].d[0];
    return false;
}

inline void start_encounter(unsigned battle) {
    begin(battle);
    at1_battle_initiative::encounter.begin(battle);
}

inline void end_encounter() {
    const auto battle = ld32(battle_pointer);
    at1_battle_initiative::encounter.end(battle);
    encounter.end(battle);
}

inline void clear(unsigned address) { encounter.require(address).clear(); }
inline void clear_committed(unsigned address) { encounter.require(address).clear_committed(); }
inline void append(unsigned address, int actor) { encounter.require(address).append(Id(actor)); }
inline void focus(unsigned address, int actor) { encounter.require(address).focus(actor); }
inline unsigned available(unsigned base, unsigned offset) {
    return encounter.require(base + offset).ordered(Order::ascending_x).size();
}
inline unsigned count(unsigned base, unsigned offset) {
    return encounter.require(base + offset).committed().size();
}
inline int committed(unsigned address, unsigned cursor) {
    return encounter.require(address).committed_at(cursor);
}
inline void selected(Cpu& c) { c.r[2].sd[0] = encounter.require(c.r[4].w[0]).selected(); }
inline void first(Cpu& c) { c.r[2].sd[0] = committed(c.r[4].w[0], 0); }
inline void advance(Cpu& c) { set32(c.r[2], next(c.r[4].w[0], c.r[5].w[0])); }
inline void mode(Cpu& c) { c.r[2].sd[0] = authored_mode(std::int16_t(ld16(c.r[4].w[0]))); }
inline void current(Cpu& c, int selector) { c.r[2].d[0] = build_current(c.r[4].w[0], selector); }
inline void team(Cpu& c) { c.r[2].d[0] = automatic_team_mask(c.r[4].w[0], c.r[5].sw[0]); }
inline void build_source(Cpu& c, unsigned address, int mode, unsigned actor) {
    c.r[2].d[0] = build(address, mode, actor);
}
inline void build_referenced(Cpu& c) { build_source(c, c.r[4].w[0], 7, ld32(c.r[18].w[0] + 16)); }

inline unsigned move_source(Cpu& c, Order axis, bool forward, unsigned fallback) {
    const auto chord = axis == Order::descending_z ? 160u : 80u;
    if (ld32(0xadea28) & chord) {
        if (fallback) {
            c.r[15].sd[0] = 0xae0000;
            return fallback;
        }
        c.r[2].sd[0] = int(Result::unavailable);
        return 0x1e297c;
    }
    const auto result = encounter.require(c.r[4].w[0]).move(axis, forward ? 1 : -1);
    c.r[2].sd[0] = int(result);
    return result == Result::moved ? 0x1e2970 : 0x1e297c;
}
}
