#pragma once

#include <array>
#include <bit>
#include <cstdint>

namespace at1::field {

// Active room membership. Object bodies are still owned by the room resource
// or by their gameplay author. Slot numbers are part of the script interface.
class ActiveRoomObjects {
public:
    static constexpr unsigned slot_count = 256;
    using Object = std::uint32_t;
    using Slots = std::array<Object, slot_count>;

    Object at(unsigned slot) const {
        return slot < slot_count ? slots_[slot] : 0;
    }

    unsigned next(unsigned slot) const {
        if (slot >= slot_count) return slot_count;
        unsigned word = slot / 64;
        auto bits = occupied_[word] & (~std::uint64_t{0} << (slot % 64));
        while (bits == 0 && ++word < occupied_.size()) bits = occupied_[word];
        return bits ? word * 64 + std::countr_zero(bits) : slot_count;
    }

    int find(Object object) const {
        // The script's reverse lookup also accepts zero and returns the first
        // unoccupied slot in that case.
        if (!object) {
            for (unsigned word = 0; word < occupied_.size(); ++word) {
                const auto holes = ~occupied_[word];
                if (holes) return int(word * 64 + std::countr_zero(holes));
            }
            return -1;
        }
        for (auto slot = next(0); slot != slot_count; slot = next(slot + 1)) {
            if (slots_[slot] == object) return int(slot);
        }
        return -1;
    }

    void clear() {
        slots_ = {};
        occupied_ = {};
    }

    const Slots& slots() const { return slots_; }

    void replace(const Slots& slots) {
        slots_ = slots;
        occupied_ = {};
        for (unsigned slot = 0; slot < slot_count; ++slot) {
            if (slots_[slot]) occupied_[slot / 64] |= std::uint64_t{1} << (slot % 64);
        }
    }

private:
    Slots slots_{};
    std::array<std::uint64_t, slot_count / 64> occupied_{};
};

inline ActiveRoomObjects active_room_objects;

} // namespace at1::field
