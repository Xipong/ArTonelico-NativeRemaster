#pragma once

#include <cstdint>

namespace ps2 {
struct Cpu;

namespace at1_encounter_gauge {

// Retail AT_ENCOUNT type-0 list and the only field draw return that owns it.
inline constexpr std::uint32_t kList = 0x42d470;
inline constexpr std::uint32_t kFillDescriptor = kList + 48;
inline constexpr std::uint32_t kFillSprite = 0x415c60;
inline constexpr std::uint32_t kDrawReturn = 0x1cae58;
inline constexpr std::int32_t kGsOriginX = 1728;
inline constexpr std::int32_t kGsOriginY = 1824;
inline constexpr int kGsFractionBits = 4;
inline constexpr std::int32_t kViewportWidth = 640;

constexpr std::uint32_t wide_x(std::uint32_t x) noexcept {
    constexpr auto right = (kGsOriginX + kViewportWidth) << kGsFractionBits;
    return (3 * x + right) / 4;
}

// Non-yielding spans in the field widget draw. The generated caller still
// owns calls, delay slots, resumption and return; these replace its data prep.
void prepare_tint(Cpu &c);    // 1CAD50 up to the original HSV conversion call
void prepare_fill(Cpu &c);    // 1CADB4 up to the original sprite list call

}
}