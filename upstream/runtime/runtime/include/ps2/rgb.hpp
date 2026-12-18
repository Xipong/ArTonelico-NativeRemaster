#pragma once
#include <bit>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace ps2 {
// One packed scanline or a contiguous frame. The destination can start at
// the source because each pixel is read before its shorter RGB triple is stored.
inline void pack_rgb(std::uint8_t *dst, const std::uint8_t *src, std::size_t count, bool bgra = false) {
    const unsigned red = bgra ? 2 : 0;
    for (std::size_t i = 0; i < count; ++i, src += 4, dst += 3) {
        const auto r = src[red], g = src[1], b = src[2 - red];
        dst[0] = r;
        dst[1] = g;
        dst[2] = b;
    }
}

inline std::uint8_t *compact_rgb(std::vector<std::uint32_t> &pixels) {
    static_assert(std::endian::native == std::endian::little);
    auto *bytes = reinterpret_cast<std::uint8_t *>(pixels.data());
    pack_rgb(bytes, bytes, pixels.size());
    return bytes;
}
} // namespace ps2
