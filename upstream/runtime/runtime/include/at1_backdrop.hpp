#pragma once

#include <cstdint>

namespace ps2::at1_backdrop {
// Retail direct fan: four PACKED (STQ, RGBA, XYZ2) vertices. GIF ignores its
// reserved bits 16..45; the player uses them to carry the source's side policy
// with this exact fan, including across scratch banks and the render queue.
inline constexpr std::uint64_t fan_tag = 0x3000000000008004ull;
inline constexpr std::uint64_t fan_regs = 0xfffffffffffff512ull;
inline constexpr std::uint64_t extend_left = 0x01543142ull << 16;
inline constexpr unsigned fan_payload = 12;
} // namespace ps2::at1_backdrop
