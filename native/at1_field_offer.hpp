#pragma once
#include "ps2/memory.hpp"

namespace ps2::at1_field_offer {
// This menu rebuilds its response-ID array from a null-terminated source list.
// The backing object is stack-reused; the retail appender reads this count
// before its first store. Reset the owner, not the sprite or palette it emits.
inline void begin_choices(std::uint32_t owner) {
    st16(owner + 2286u, 0);
}
}
