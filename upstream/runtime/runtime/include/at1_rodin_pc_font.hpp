#pragma once
#include "at1_native_ui.hpp"
#include <array>
#include <cstdint>

namespace at1::rodin_pc_font {
// Exact em24/4x catalog contours -> a 24x24 alpha4 PC glyph tile. The entire
// alphabet uses one 20/24 em transform, x inset 2 and baseline 19. PC UI
// deliberately uses proportional ink widths instead of the source catalog
// fullwidth Cyrillic advances. Only horizontal placement/advance is normalized;
// contours, vertical bearings and the common scale are preserved. Coordinates
// below are in 1/24 tile-pixel units, so every dense sample has extent 5x5.
// Provenance/em validation belongs to the catalog owner. No allocations,
// horizontal squeeze, guessed fallback glyph or cropping occurs here.
template<class DenseGlyph>
bool convert(const DenseGlyph &g, native_ui::Glyph &out) {
    if (g.x < -192 || g.x > 192 || g.y < -192 || g.y > 192 ||
        g.width > 192 || g.height > 192 || g.advance <= 0 ||
        g.advance > 192*64 || g.alpha.size() != std::size_t(g.width)*g.height ||
        ((g.width == 0) != (g.height == 0))) return false;
    const int advance = g.width ? (int(g.width)*5+23)/24+2 : 7;
    if (advance < 1 || advance > 24) return false;
    native_ui::Glyph next; next.advance = advance;
    if (!g.width) { out = next; return true; } // explicit .35em space
    const int left = 48, top = 456 + g.y*5;
    const int right = left + int(g.width)*5, bottom = top + int(g.height)*5;
    if (left < 0 || top < 0 || right > 576 || bottom > 576) return false;
    std::array<std::uint32_t,24*24> coverage{};
    bool ink = false;
    for (unsigned sy=0; sy<g.height; ++sy) for (unsigned sx=0; sx<g.width; ++sx) {
        const auto alpha = g.alpha[std::size_t(sy)*g.width+sx];
        if (!alpha) continue;
        ink = true;
        const int x0=left+int(sx)*5, x1=x0+5, y0=top+int(sy)*5, y1=y0+5;
        for (int y=y0/24; y<=(y1-1)/24; ++y)
        for (int x=x0/24; x<=(x1-1)/24; ++x) {
            const unsigned area=unsigned((std::min(x1,(x+1)*24)-std::max(x0,x*24))*
                                         (std::min(y1,(y+1)*24)-std::max(y0,y*24)));
            coverage[std::size_t(y)*24+x] += unsigned(alpha)*area;
        }
    }
    if (!ink) return false;
    for (unsigned y=0; y<24; ++y) for (unsigned x=0; x<24; ++x) {
        const auto a=(coverage[y*24+x]*15+73440)/146880; // 255 * 24 * 24
        next.alpha4[y*12+x/2] |= std::uint8_t(a << ((x&1)*4));
    }
    out = next; return true;
}

// Optional 4x tile retains catalog detail for QHD/UHD. Its normalized inset,
// baseline, advance and contour transform are exactly the low tile's times four.
// One immutable allocation per glyph, prepared for the entire family before
// publication. The old low tile remains for diagnostics, not mixed GPU fallback.
template<class DenseGlyph>
bool convert_high(const DenseGlyph &g, native_ui::Glyph &out) {
    native_ui::Glyph next;
    if(!convert(g,next)) return false;
    auto high=std::make_shared<native_ui::HighGlyph>();
    std::array<std::uint32_t,96*96> coverage{};
    const int left=192, top=1824+g.y*20;
    for(unsigned sy=0;sy<g.height;++sy)for(unsigned sx=0;sx<g.width;++sx) {
        const auto alpha=g.alpha[std::size_t(sy)*g.width+sx];
        if(!alpha) continue;
        const int x0=left+int(sx)*20,x1=x0+20,y0=top+int(sy)*20,y1=y0+20;
        for(int y=y0/24;y<=(y1-1)/24;++y)for(int x=x0/24;x<=(x1-1)/24;++x) {
            const auto area=unsigned((std::min(x1,(x+1)*24)-std::max(x0,x*24))*
                                     (std::min(y1,(y+1)*24)-std::max(y0,y*24)));
            coverage[std::size_t(y)*96+x]+=unsigned(alpha)*area;
        }
    }
    for(unsigned y=0;y<96;++y)for(unsigned x=0;x<96;++x) {
        const auto a=(coverage[y*96+x]*15+73440)/146880;
        (*high)[y*48+x/2]|=std::uint8_t(a<<((x&1)*4));
    }
    next.high=std::move(high);out=std::move(next);return true;
}
}
