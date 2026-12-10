#pragma once

#include "ps2/generated.hpp"
#include "ps2/memory.hpp"
#include "ps2/state.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <limits>
#include <stdexcept>

namespace ps2::at1_scene_registry {

inline constexpr unsigned slot_count = 30;
inline constexpr unsigned actor_bytes = 432;

struct ActorRegistration {
    std::uint32_t address{};
    std::uint64_t generation{};
};

// The field owns membership and registration identities. Actor records still
// belong to the simulation, script, animation and resource APIs using them.
class Registry {
    static constexpr auto all = (std::uint32_t{1} << slot_count) - 1;
    std::array<ActorRegistration, slot_count> slots_{};
    std::uint32_t occupied_{};
    std::uint64_t generation_{};

    static unsigned next_slot(std::uint32_t slots, unsigned first) noexcept {
        if (first >= slot_count) return slot_count;
        const auto eligible = slots & (all << first);
        return eligible ? std::countr_zero(eligible) : slot_count;
    }

public:
    ActorRegistration registration(unsigned slot) const noexcept {
        return slot < slot_count ? slots_[slot] : ActorRegistration{};
    }

    unsigned next(unsigned first) const noexcept { return next_slot(occupied_, first); }
    unsigned next_free(unsigned first) const noexcept { return next_slot(~occupied_ & all, first); }

    unsigned unique_slot(std::uint32_t address, unsigned first = 0) const noexcept {
        unsigned match = slot_count;
        for (auto slot = next(first); slot < slot_count; slot = next(slot + 1)) {
            if (slots_[slot].address != address) continue;
            if (match != slot_count) return slot_count;
            match = slot;
        }
        return match;
    }

    void set(unsigned slot, std::uint32_t address) {
        if (slot >= slot_count) throw std::runtime_error("invalid field actor slot");
        if (generation_ == std::numeric_limits<std::uint64_t>::max()) {
            throw std::runtime_error("field actor registration generation exhausted");
        }
        slots_[slot] = {address, ++generation_};
        const auto mask = std::uint32_t{1} << slot;
        occupied_ &= ~mask;
        if (address) occupied_ |= mask;
    }

    void clear(unsigned first = 0, unsigned end = slot_count) {
        for (auto slot = next(first); slot < end; slot = next(slot + 1)) set(slot, 0);
    }

    void state(state::Stream &stream) {
        // The game card stores its own campaign state. A diagnostic checkpoint
        // can also resume between a source callback and its publication.
        auto saved = *this;
        stream.tag("actors");
        stream.pod(saved.generation_);
        for (auto &actor : saved.slots_) {
            stream.pod(actor.address);
            stream.pod(actor.generation);
        }
        if (!stream.loading()) return;
        if (saved.generation_ == std::numeric_limits<std::uint64_t>::max()) {
            throw std::runtime_error("invalid field actor generation in checkpoint");
        }
        saved.occupied_ = 0;
        for (unsigned slot = 0; slot < slot_count; ++slot) {
            auto [address, generation] = saved.slots_[slot];
            if (generation > saved.generation_ || (address && (!generation ||
                address < 0x100000 || address > kRamSize - actor_bytes || (address & 15u)))) {
                throw std::runtime_error("invalid field actor registration in checkpoint");
            }
            if (address) saved.occupied_ |= std::uint32_t{1} << slot;
        }
        *this = saved;
    }
};

inline Registry actors;
// Presentation observers receive the actual simulation membership event.
// They never control the registry, guest schedule or its checkpoint state.
inline void (*source_membership)(unsigned,ActorRegistration,ActorRegistration){};
inline void set_source(unsigned slot,std::uint32_t address) {
    const auto previous=actors.registration(slot);
    actors.set(slot,address);
    if(source_membership)source_membership(slot,previous,actors.registration(slot));
}

inline std::uint32_t actor_at(unsigned slot) noexcept {
    return actors.registration(slot).address;
}

// Several source callbacks can suspend before the unregister or construction
// is finished. Their existing continuations carry the slot as an address.
// Decode only that token; the old memory at this address is never consulted.
inline constexpr unsigned original_base = 0xd11e20;
inline unsigned source_slot(std::uint32_t address) noexcept {
    return (address - original_base) / sizeof(std::uint32_t);
}
inline std::uint32_t source_actor(std::uint32_t address) noexcept {
    return actor_at(source_slot(address));
}
inline void source_register(std::uint32_t address, std::uint32_t actor) {
    set_source(source_slot(address), actor);
}

// Skip vacant slots (or occupied slots while allocating), preserving the
// scheduler boundary of the still-recompiled caller if reached. A yield can
// change membership before the next accepted slot is selected.
inline bool skip_slots(Cpu &c, unsigned reg, unsigned per_slot, std::uint32_t resume,
                       bool find_free = false) {
    constexpr unsigned last = slot_count - 1;
    unsigned from = c.r[reg].w[0];
    while (from < last) {
        const unsigned match = find_free ? actors.next_free(from) : actors.next(from);
        const unsigned to = match < last ? match : last;
        if (to == from) return false;
        const unsigned until_yield = c.budget < 0 ? 1u : unsigned(c.budget) / per_slot + 1;
        const unsigned skipped = std::min(to - from, until_yield);
        from += skipped;
        set32(c.r[reg], from);
        set32(c.r[15], 4 * from);
        c.budget -= int(skipped * per_slot);
        if (c.budget < 0 && preempt(c)) {
            c.pc = resume | kUnwind;
            return true;
        }
    }
    return false;
}

inline bool initialize(Cpu &c) {
    unsigned first = c.r[14].w[0];
    while (first < slot_count) {
        const unsigned until_yield = c.budget < 0 ? 1u : unsigned(c.budget) / 7 + 1;
        const unsigned removed = std::min(slot_count - first, until_yield);
        const unsigned end = first + removed;
        for(auto slot=actors.next(first);slot<end;slot=actors.next(slot+1))set_source(slot,0);
        first = end;
        set32(c.r[14], first);
        c.budget -= int(7 * removed);
        if (first < slot_count && c.budget < 0 && preempt(c)) {
            c.pc = 0x1aed60 | kUnwind;
            return true;
        }
    }
    return false;
}
inline unsigned initialize_continuation(Cpu &c) {
    return initialize(c) ? 0u : 0x1aed7cu;
}

inline void publish_player(Cpu &c) {
    set_source(0, c.r[4].w[0]);
    c.budget -= 3;
    c.pc = c.r[31].w[0];
}

inline void query(Cpu &c, unsigned key_offset, std::uint32_t resume_pc, bool resumed) {
    if (!resumed) {
        set32(c.r[13], original_base);
        set32(c.r[14], 0);
        c.budget -= 4;
    }
    for (;;) {
        if (skip_slots(c, 14, 7, resume_pc)) return;
        const auto slot = c.r[14].w[0];
        const auto address = actor_at(slot);
        set32(c.r[2], address);
        c.budget -= 4;
        if (address) {
            const auto key = static_cast<std::int16_t>(ld16(address + key_offset));
            c.budget -= 3;
            if (key == c.r[4].sd[0]) {
                c.r[15].sd[0] = key;
                break;
            }
            --c.budget;
        }
        c.budget -= 3;
        set32(c.r[14], slot + 1);
        set32(c.r[15], 4 * (slot + 1));
        if (slot + 1 == slot_count) {
            set32(c.r[2], 0);
            --c.budget;
            break;
        }
        if (c.budget < 0 && preempt(c)) {
            c.pc = resume_pc | kUnwind;
            return;
        }
    }
    c.budget -= 2;
    c.pc = c.r[31].w[0];
}

} // namespace ps2::at1_scene_registry
