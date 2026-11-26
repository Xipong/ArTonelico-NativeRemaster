#pragma once

#include <cstdint>

namespace at1::effect_recipe {

// Author families selected by the retail render table. Mode numbers stop at
// this source boundary; geometry, surfaces and materials reach the renderer.
[[nodiscard]] constexpr bool plain_mode(std::uint32_t mode) noexcept {
    return mode==0 || mode==6 || mode==7;
}

[[nodiscard]] constexpr bool external_mode(std::uint32_t mode) noexcept { return mode==36; }
[[nodiscard]] constexpr bool offset_mode(std::uint32_t mode) noexcept { return mode==37; }

[[nodiscard]] constexpr bool layered_mode(std::uint32_t mode,std::uint32_t subtype) noexcept {
    switch (mode) {
    case 1: case 2: case 8: case 9: case 11: case 13: case 14: case 15:
    case 16: case 33: case 34: case 35: return true;
    case 10: return subtype>=2;
    default: return false;
    }
}

// Retail 2f0a3fe2: the dispatch table at 0x9a0cb8 routes these modes to
// 0x17f244 -> 0x17e5f0 with a1=1. The author reads the same actor/layer
// layout and never switches on the mode. Mode 10 has an additional unsigned
// subtype test at 0x17f21c; its other branch uses a different author.
[[nodiscard]] constexpr bool horizontal_wave_mode(std::uint32_t mode,
                                                   std::uint32_t subtype) noexcept {
    switch (mode) {
    case 3: case 12: case 17: case 18: case 21: return true;
    case 10: return subtype<2;
    default: return false;
    }
}

// These table entries use the same author and return boundary, but pass
// a1=0 at 0x17f1b0. The generations and side effects are shared; only the
// inner band author changes from 0x17bf44 to 0x17bb2c.
[[nodiscard]] constexpr bool vertical_wave_mode(std::uint32_t mode) noexcept {
    return mode==4 || mode==19 || mode==20;
}

[[nodiscard]] constexpr bool wave_mode(std::uint32_t mode, std::uint32_t subtype) noexcept {
    return horizontal_wave_mode(mode,subtype) || vertical_wave_mode(mode);
}

} // namespace at1::effect_recipe
