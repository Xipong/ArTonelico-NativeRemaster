#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <unordered_map>

namespace at1::field {

// The game exposes 256 room slots to scripts. Preserve their order separately
// for each kind of work, including two slots referring to one object.
struct RoomSlotMask {
    static constexpr unsigned end = 256;
    std::array<std::uint64_t, end / 64> words{};

    void set(unsigned slot, bool value) {
        const auto flag = std::uint64_t{1} << (slot % 64);
        if (value) words[slot / 64] |= flag;
        else words[slot / 64] &= ~flag;
    }

    bool at(unsigned slot) const {
        return slot < end && (words[slot / 64] >> (slot % 64) & 1);
    }

    unsigned next(unsigned slot) const {
        if (slot >= end) return end;
        unsigned word = slot / 64;
        auto bits = words[word] & (~std::uint64_t{0} << (slot % 64));
        while (!bits && ++word < words.size()) bits = words[word];
        return bits ? word * 64 + std::countr_zero(bits) : end;
    }

    unsigned extent(unsigned first, unsigned limit) const {
        while (first < limit) {
            const auto part = std::min(limit - first, (limit - 1) % 64 + 1);
            const auto start = limit - part;
            const auto shifted = words[start / 64] >> (start % 64);
            const auto clipped = part == 64 ? shifted : shifted & ((std::uint64_t{1} << part) - 1);
            if (clipped) return unsigned(start + std::bit_width(clipped));
            limit = start;
        }
        return 0;
    }

    unsigned count(unsigned first, unsigned limit) const {
        unsigned count = 0;
        while (first < limit) {
            const auto part = std::min(limit - first, 64u - first % 64);
            const auto shifted = words[first / 64] >> (first % 64);
            const auto clipped = part == 64 ? shifted : shifted & ((std::uint64_t{1} << part) - 1);
            count += std::popcount(clipped);
            first += part;
        }
        return count;
    }
};

// Active room membership. Object bodies are still owned by the room resource
// or by their gameplay author. Slot numbers are part of the script interface.
class ActiveRoomObjects {
public:
    static constexpr unsigned slot_count = RoomSlotMask::end;
    using Object = std::uint32_t;
    using Slots = std::array<Object, slot_count>;

    Object at(unsigned slot) const {
        return slot < slot_count ? slots_[slot] : 0;
    }

    unsigned next(unsigned slot) const { return occupied_.next(slot); }

    const RoomSlotMask& occupied() const { return occupied_; }

    auto memberships(Object object) const { return memberships_.equal_range(object); }

    int find(Object object) const {
        // The script's reverse lookup also accepts zero and returns the first
        // unoccupied slot in that case.
        if (!object) {
            for (unsigned word = 0; word < occupied_.words.size(); ++word) {
                const auto holes = ~occupied_.words[word];
                if (holes) return int(word * 64 + std::countr_zero(holes));
            }
            return -1;
        }
        const auto [first, last] = memberships(object);
        unsigned slot = slot_count;
        for (auto it = first; it != last; ++it) slot = std::min(slot, it->second);
        return slot == slot_count ? -1 : int(slot);
    }

    void clear() {
        slots_ = {};
        occupied_ = {};
        memberships_.clear();
    }

    const Slots& slots() const { return slots_; }

    bool erase(Object object) {
        const auto [first, last] = memberships(object);
        if (first == last) return false;
        for (auto it = first; it != last; ++it) {
            slots_[it->second] = 0;
            occupied_.set(it->second, false);
        }
        memberships_.erase(first, last);
        return true;
    }

    void replace(const Slots& slots) {
        slots_ = slots;
        occupied_ = {};
        memberships_.clear();
        memberships_.reserve(slot_count);
        for (unsigned slot = 0; slot < slot_count; ++slot) {
            if (const auto object = slots_[slot]) {
                occupied_.set(slot, true);
                memberships_.emplace(object, slot);
            }
        }
    }

private:
    Slots slots_{};
    RoomSlotMask occupied_{};
    std::unordered_multimap<Object, unsigned> memberships_;
};

inline ActiveRoomObjects active_room_objects;

} // namespace at1::field
