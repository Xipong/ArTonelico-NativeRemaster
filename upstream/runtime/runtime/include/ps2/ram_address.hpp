#pragma once

#include <cstdint>

namespace ps2::ram_address {

inline constexpr std::uint32_t kSize = 32u << 20;

// The EE memory owner uses these same aliases before dispatching RAM, VU and
// MMIO. A RAM observer must not invent a different physical address mapping.
inline constexpr std::uint32_t physical(std::uint32_t address) noexcept {
    if (address >= 0x80000000u && address < 0xc0000000u) return address & 0x1fffffffu;
    const auto top = address >> 28;
    return top == 2u || top == 3u ? address & 0x0fffffffu : address;
}

// kSize denotes a non-RAM address; scratchpad/MMIO are never RAM aliases.
inline constexpr std::uint32_t offset(std::uint32_t address) noexcept {
    const auto at = physical(address);
    return at < 0x10000000u ? at & (kSize - 1) : kSize;
}

} // namespace ps2::ram_address
