#pragma once

#include "at1_native_ui.hpp"
#include "ps2/font_raster.hpp"

namespace at1::pc_caption_font {
inline constexpr int source_em = 19;

// An em19/4x face fits unscaled in the high PC tile. The logical origin has a
// two-pixel left inset and a baseline at 19. The 24px tile integrates the same
// contours at one quarter of their source resolution.
inline bool convert(const ps2::font::Glyph &glyph, native_ui::Glyph &out) {
    constexpr int density = 4;
    constexpr int extent = 96;
    constexpr int left = 2 * density;
    constexpr int baseline = 19 * density;
    if (glyph.x < -192 || glyph.x > 192 || glyph.y < -192 || glyph.y > 192 ||
        glyph.width > 192 || glyph.height > 192 || glyph.advance <= 0 ||
        glyph.advance > 192 * 64 || glyph.alpha.size() != std::size_t(glyph.width) * glyph.height ||
        ((glyph.width == 0) != (glyph.height == 0))) return false;

    const int top = baseline + glyph.y;
    native_ui::Glyph next;
    auto high = std::make_shared<native_ui::HighGlyph>();
    if (!ps2::font::pack_alpha4<extent, density>(glyph.bitmap(), left, top, *high, &next.alpha4))
        return false;
    if (glyph.width && std::none_of(glyph.alpha.begin(), glyph.alpha.end(), [](auto a) { return a != 0; }))
        return false;
    next.advance = glyph.width ? (int(glyph.width) + density - 1) / density + 2 : 7;
    next.high = std::move(high);
    out = std::move(next);
    return true;
}
}
