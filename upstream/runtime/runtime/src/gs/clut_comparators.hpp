#pragma once

#include "ps2/state.hpp"

#include <array>
#include <cstdint>
#include <stdexcept>

namespace ps2::gs {

// Two internal CBP registers of the GS CLUT. They are not the current TEX0
// or palette source: unconditional CLD1 leaves them untouched.
struct ClutComparators {
    static constexpr std::uint32_t unknown = ~0u;
    std::array<std::uint32_t, 2> cbp{}; // both zero after GS reset

    bool load(std::uint32_t cld, std::uint32_t base) noexcept {
        switch (cld) {
        case 1: return true;
        case 2: case 3: cbp[cld-2]=base; return true;
        case 4: case 5:
            if (cbp[cld-4]==base) return false;
            cbp[cld-4]=base;
            return true;
        default: return false;
        }
    }

    void state(ps2::state::Stream &s) {
        if (s.version() >= 13) {
            auto saved=cbp;
            s.pod(saved);
            for (const auto base:saved)
                if (base>0x3fffu && base!=unknown) throw std::runtime_error("invalid GS CLUT comparator");
            if (s.loading()) cbp=saved;
        } else if (s.loading()) {
            // v4..v12 saved the actual palette, not these comparators.
            // Preserve those palette bytes; the next conditional load in
            // each bank establishes an unambiguous comparison value.
            cbp={unknown,unknown};
        }
    }
};

} // namespace ps2::gs
