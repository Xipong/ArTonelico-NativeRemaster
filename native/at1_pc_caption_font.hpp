#pragma once

#include "at1_native_ui.hpp"

namespace at1::pc_caption_font {
inline constexpr int source_em = 19;

// An em19/4x face fits unscaled in the high PC tile. The logical origin has a
// two-pixel left inset and a baseline at 19. The 24px tile integrates the same
// contours at one quarter of their source resolution.
template<class DenseGlyph>
bool convert(const DenseGlyph &glyph, native_ui::Glyph &out) {
    constexpr int density = 4;
    constexpr int extent = 96;
    constexpr int left = 2 * density;
    constexpr int baseline = 19 * density;
    if (glyph.x < -192 || glyph.x > 192 || glyph.y < -192 || glyph.y > 192 ||
        glyph.width > 192 || glyph.height > 192 || glyph.advance <= 0 ||
        glyph.advance > 192 * 64 || glyph.alpha.size() != std::size_t(glyph.width) * glyph.height ||
        ((glyph.width == 0) != (glyph.height == 0))) return false;

    const int top = baseline + glyph.y;
    if (top < 0 || top + int(glyph.height) > extent || left + int(glyph.width) > extent)
        return false;
    native_ui::Glyph next;
    next.advance = glyph.width ? (int(glyph.width) + density - 1) / density + 2 : 7;
    auto high = std::make_shared<native_ui::HighGlyph>();
    std::array<unsigned, 24 * 24> coverage{};
    bool ink = false;
    for (unsigned sy = 0; sy < glyph.height; ++sy) {
        const unsigned y = unsigned(top) + sy;
        for (unsigned sx = 0; sx < glyph.width; ++sx) {
            const unsigned x = left + sx;
            const auto alpha = glyph.alpha[std::size_t(sy) * glyph.width + sx];
            ink |= alpha != 0;
            (*high)[y * 48 + x / 2] |= std::uint8_t(((unsigned(alpha) * 15 + 127) / 255) << ((x & 1) * 4));
            coverage[(y / density) * 24 + x / density] += alpha;
        }
    }
    if (glyph.width && !ink) return false;
    constexpr unsigned max_coverage = 255 * density * density;
    for (unsigned y = 0; y < 24; ++y) {
        for (unsigned x = 0; x < 24; ++x) {
            const unsigned alpha = (coverage[y * 24 + x] * 15 + max_coverage / 2) / max_coverage;
            next.alpha4[y * 12 + x / 2] |= std::uint8_t(alpha << ((x & 1) * 4));
        }
    }
    next.high = std::move(high);
    out = std::move(next);
    return true;
}
}
