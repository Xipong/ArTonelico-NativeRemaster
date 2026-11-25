#pragma once

#include "../gs.hpp"

#include <bit>
#include <cstdint>

namespace ps2::gs::gpu::native_bank_clear {

// Byte interval in the logical 4 MiB store; the caller expands both ends by
// SCALE² for the actual WebGPU buffer, whose samples are interleaved per word.
struct Fill {
    std::uint32_t begin = 0, bytes = 0;
    bool only_draw = false;
    explicit operator bool() const { return bytes != 0; }
};

// Exact compatibility raster prefix, from normalized sprite and setup words.
// A full-pitch rectangle of whole swizzle pages visits every physical word
// exactly once (twice, in separate lanes, for CT16/CT16S). Only packed zero
// across ALL lanes can become a WebGPU buffer clear. CT24 is never CT32 here.
inline Fill plan(const std::uint32_t *r, const std::uint32_t *s) {
    constexpr auto unsupported = 2u | 4u | 8u | 64u | 128u | 4096u; // texture, fog, blend, alpha test, DATE, FBA
    if (r[1] != 1 || r[13] || (s[0] & unsupported) || s[4] || (s[7] >> 28) ||
        ((s[0] & 512u) && (!(s[0] & 32u) || ((s[7] >> 8) & 3u) != 1u))) return {};
    const std::uint32_t page_h = s[3] == PSMCT32 ? 32 : (s[3] == PSMCT16 || s[3] == PSMCT16S) ? 64 : 0;
    const std::uint32_t width = s[2] * 64;
    if (!page_h || !width || width > 2048 || (s[1] & 31u) || s[1] >= kMemorySize / 256u) return {};
    const std::uint32_t y = r[2] >> 16;
    const std::uint32_t end_y = (r[3] >> 16) + 1u;
    if ((r[2] & 65535u) || (r[3] & 65535u) != width-1 || end_y <= y || end_y > 2048 ||
        y % page_h || end_y % page_h) return {};
    if (std::bit_cast<float>(r[4]) != 0 || std::bit_cast<float>(r[5]) != static_cast<float>(y) ||
        std::bit_cast<float>(r[6]) != static_cast<float>(width) || std::bit_cast<float>(r[7]) != static_cast<float>(end_y-y) ||
        (s[10] & 65535u) || (s[10] >> 16) < width-1 || (s[11] & 65535u) > y || (s[11] >> 16) < end_y-1) return {};
    const std::uint32_t page_bytes = 8192;
    const std::uint32_t begin = s[1]*256u + (y / page_h)*s[2]*page_bytes;
    const std::uint32_t bytes = ((end_y-y) / page_h)*s[2]*page_bytes;
    if (begin >= kMemorySize || bytes > kMemorySize-begin) return {};
    return {begin, bytes};
}

} // namespace ps2::gs::gpu::native_bank_clear
