#pragma once

#include <array>
#include <cstdint>
#include <limits>

namespace at1::effect_recipe {

enum class WaveRoute { none, horizontal, vertical };
struct WaveDispatch {
    WaveRoute route{};
    std::uint32_t last_subtype{std::numeric_limits<std::uint32_t>::max()};
};

// Retail 2f0a3fe2, render table 0x9a0cb8. These entries share the author
// 0x17f244 -> 0x17e5f0: a1=1 selects horizontal bands, a1=0 vertical bands.
// Keep the mode and its unsigned subtype admission together. Mode 5 has a
// different composite author/continuation ABI and is deliberately absent.
// Direct indexing keeps this selection bounded without a handler search.
inline constexpr auto wave_dispatch = [] {
    std::array<WaveDispatch,22> table{};
    table[3]  = {WaveRoute::horizontal};
    table[4]  = {WaveRoute::vertical};
    table[10] = {WaveRoute::horizontal,1}; // 0x17f21c: subtype < 2
    table[12] = {WaveRoute::horizontal};
    table[17] = {WaveRoute::horizontal};
    table[18] = {WaveRoute::horizontal};
    table[19] = {WaveRoute::vertical};
    table[20] = {WaveRoute::vertical};
    table[21] = {WaveRoute::horizontal};
    return table;
}();

[[nodiscard]] constexpr WaveRoute wave_route(std::uint32_t mode,
                                            std::uint32_t subtype) noexcept {
    if (mode>=wave_dispatch.size()) return WaveRoute::none;
    const auto &entry=wave_dispatch[mode];
    return subtype<=entry.last_subtype ? entry.route : WaveRoute::none;
}

[[nodiscard]] constexpr bool horizontal_wave_mode(std::uint32_t mode,
                                                   std::uint32_t subtype) noexcept {
    return wave_route(mode,subtype)==WaveRoute::horizontal;
}

// These table entries use the same author and return boundary, but pass
// a1=0 at 0x17f1b0. The generations and side effects are shared; only the
// inner band author changes from 0x17bf44 to 0x17bb2c.
[[nodiscard]] constexpr bool vertical_wave_mode(std::uint32_t mode) noexcept {
    return wave_route(mode,0)==WaveRoute::vertical;
}

[[nodiscard]] constexpr bool wave_mode(std::uint32_t mode, std::uint32_t subtype) noexcept {
    return wave_route(mode,subtype)!=WaveRoute::none;
}

} // namespace at1::effect_recipe
