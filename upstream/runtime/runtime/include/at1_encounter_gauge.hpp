#pragma once

#include "at1_ui_coordinates.hpp"
#include <array>
#include <atomic>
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

inline std::uint32_t wide_x(std::uint32_t x) noexcept {
    constexpr auto right = (kGsOriginX + kViewportWidth) << kGsFractionBits;
    return static_cast<std::uint32_t>(::at1::ui_coordinates::source::floor_fixed(
        ::at1::camera::project_x(x,2.0*right,::at1::camera::active_x_scale())));
}

// Optional host-only preparation. No resource hint owns the gameplay or
// rendering admission, and the callback is empty in standalone fixtures.
inline std::atomic<void(*)() noexcept> field_resources{};

// Non-yielding spans in the field widget draw. The generated caller still
// owns calls, delay slots, resumption and return; these replace its data prep.
void prepare_tint(Cpu &c);    // 1CAD50 up to the original HSV conversion call
void prepare_fill(Cpu &c);    // 1CADB4 up to the original sprite list call

// Immutable, packet-free inputs to the one AT_ENCOUNT family. The array
// follows the owner's original draw order: backing, optional fill, frame.
// Authored source metadata is copied, not inferred from TEX0 or screen bounds.
struct PreparedSprite {
    std::array<std::uint8_t,48> descriptor{};
    std::array<std::uint8_t,20> sprite{};
};
struct PreparedDraw {
    std::array<PreparedSprite,3> sprites{};
    std::int32_t x{}, y{};
    unsigned count{};
};

// At the 119060 list entry reached from the bound 1CAE50 call, after the JAL
// delay slot. This reads the prepared source only. It is NOT a render
// acceptance signal and must never suppress the original list call by itself.
// On refusal the output, CPU, RAM, and scratch are unchanged.
bool capture_prepared_draw(const Cpu &c, PreparedDraw &out) noexcept;

// Use at the pinned 1CAE50 call seam, after data prep and before the original
// JAL. Its delay slot passes s2 as a0. No guest register is written here.
bool capture_prepared_draw_before_call(const Cpu &c, PreparedDraw &out) noexcept;

}
}