#pragma once

#include "at1_battle_materials.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <optional>
#include <span>

namespace at1::battle_glyphs {

struct Atlas {
    std::span<const std::uint8_t> indices;
    std::span<const std::uint8_t> palette;
    std::uint32_t pixel(unsigned x, unsigned y) const {
        const unsigned i = indices[y*256+x];
        const unsigned csm1 = (i & ~24u) | ((i & 8u) << 1) | ((i & 16u) >> 1);
        return word(palette, csm1*4);
    }
    static std::uint32_t word(std::span<const std::uint8_t> data, std::size_t at) {
        return std::uint32_t(data[at]) | (std::uint32_t(data[at+1]) << 8) |
            (std::uint32_t(data[at+2]) << 16) | (std::uint32_t(data[at+3]) << 24);
    }
};

inline std::optional<Atlas> find_atlas(const resources::SourceCatalog &sources) {
    const resources::SourceAsset *sheet = nullptr;
    for (const auto &asset : sources.assets) {
        if (!battle_materials::owns(battle_materials::stats, asset)) continue;
        if (sheet) return {};
        sheet = &asset;
    }
    if (!sheet) return {};
    const std::span<const std::uint8_t> data = sheet->tim2;
    if (data.size()<64 || std::memcmp(data.data(),"TIM2",4) ||
        (data[4]!=3 && data[4]!=4) || data[5] || data[6]!=1 || data[7] ||
        data[32]!=0 || data[33]!=1 || data[34]!=3 || data[35]!=5 ||
        Atlas::word(data,36)!=0x00800100u ||
        ((Atlas::word(data,40)>>20)&63u)!=0x13 || ((Atlas::word(data,44)>>19)&1023u)) return {};
    constexpr std::size_t image = 256*128, palette = 256*4;
    const auto sized = Atlas::word(data,28);
    const std::size_t header = sized & 65535u, start = 16+header;
    if (header<48 || header%16 || (sized>>16)!=256 ||
        Atlas::word(data,20)!=palette || Atlas::word(data,24)!=image ||
        Atlas::word(data,16)!=header+image+palette || data.size()!=start+image+palette) return {};
    const auto colors = data.subspan(start+image,palette);
    for (unsigned i=0; i<256; ++i)
        if (colors[i*4+3]>128) return {};
    return Atlas{data.subspan(start,image),colors};
}

struct Cell { char32_t scalar; unsigned x, advance; };
// Finite-volume reconstruction, not a replacement font or a sharpen pass.
// Each original texel owns 4x4 samples. Opposite samples have equal/opposite
// coverage deltas, preserving its exact opacity mass and its material RGB.
// Empty texels remain empty, full texels remain full, and logical bounds,
// advance, outline palette and baseline are never inferred or changed.
inline bool reconstruct_coverage(native_ui::Canvas &canvas) {
    if (!native_ui::valid(canvas) || canvas.raster_scale != 1 ||
        canvas.glyph_mode || canvas.sprite_state || canvas.textured_state ||
        canvas.width > 160 || canvas.height > 40) return false;
    for (auto p : canvas.rgba) if ((p >> 24) > 128) return false;
    const int width = int(canvas.width), height = int(canvas.height);
    std::vector<std::uint32_t> dense(canvas.rgba.size()*16);
    const auto alpha = [&](int x, int y) {
        // Zero extension: do not borrow another glyph's atlas decoration.
        return x<0 || y<0 || x>=width || y>=height ? 0 :
            int(canvas.rgba[std::size_t(y)*width+x] >> 24);
    };
    const auto slope = [](int before, int center, int after) {
        const int a=center-before, b=after-center;
        if ((a>0 && b>0) || (a<0 && b<0))
            return a>0 ? std::min(a,b) : std::max(a,b);
        return 0; // no new extrema or ringing around thin strokes
    };
    for (int y=0; y<height; ++y) for (int x=0; x<width; ++x) {
        const auto p=canvas.rgba[std::size_t(y)*width+x];
        const int a=int(p>>24), sx=slope(alpha(x-1,y),a,alpha(x+1,y)),
                  sy=slope(alpha(x,y-1),a,alpha(x,y+1));
        const int limit=std::min(a,128-a);
        for (int v=0; v<4; ++v) for (int u=0; u<4; ++u) {
            // Pixel-center offsets [-3,-1,1,3]/8. Signed division truncates
            // symmetrically, so opposite subtexels sum to precisely 2*a.
            const int delta=std::clamp(((2*u-3)*sx+(2*v-3)*sy)/8,-limit,limit);
            const auto coverage=unsigned(a+delta);
            dense[std::size_t(4*y+v)*unsigned(4*width)+4*x+u]=
                coverage ? (p&0xffffffu)|(coverage<<24) : 0;
        }
    }
    canvas.rgba=std::move(dense);
    canvas.raster_scale=4;
    return true;
}

// Two bounded edge-directed 2x passes: select only original material samples,
// never average the white face into its dark outline. Unlike a generic sharpen,
// this reconstructs matching diagonal runs and leaves isolated stems alone.
inline bool reconstruct_original(native_ui::Canvas &canvas) {
    if (!native_ui::valid(canvas) || canvas.raster_scale != 1 ||
        canvas.glyph_mode || canvas.sprite_state || canvas.textured_state ||
        canvas.width > 160 || canvas.height > 40) return false;
    auto conservative=canvas;
    if (!reconstruct_coverage(conservative)) return false;
    auto pixels=canvas.rgba;
    unsigned width=canvas.width, height=canvas.height;
    for (unsigned pass=0; pass<2; ++pass) {
        std::vector<std::uint32_t> next(pixels.size()*4);
        const auto sample=[&](int x,int y) {
            const auto p=pixels[std::size_t(std::clamp(y,0,int(height)-1))*width+
                                unsigned(std::clamp(x,0,int(width)-1))];
            return (p>>24) ? p : 0u; // transparent RGB is not an edge
        };
        for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
            const auto b=sample(x,int(y)-1),d=sample(int(x)-1,y),e=sample(x,y),
                       f=sample(x+1,y),h=sample(x,y+1);
            std::array<std::uint32_t,4> q{e,e,e,e};
            if (b!=h && d!=f) q={d==b?d:e,b==f?f:e,d==h?d:e,h==f?f:e};
            for (unsigned i=0;i<4;++i)
                next[std::size_t(2*y+i/2)*2*width+2*x+i%2]=q[i];
        }
        pixels=std::move(next); width*=2; height*=2;
    }
    std::uint64_t original=0,reconstructed=0;
    for (auto p:canvas.rgba) original+=p>>24;
    for (auto p:pixels) reconstructed+=p>>24;
    original*=16;
    const auto difference=original>reconstructed ? original-reconstructed : reconstructed-original;
    // Never materially lighten/thicken a glyph. Unusual one-pixel art remains
    // on the exact per-texel mass-preserving path instead of guessed geometry.
    if (difference*100<=original*2) conservative.rgba=std::move(pixels);
    canvas=std::move(conservative);
    return true;
}

inline constexpr std::array stat_glyphs{
    Cell{U'H',192,13}, Cell{U'M',218,15}, Cell{U'P',205,13},
};

inline bool render_stat(const Atlas &font, std::u32string_view text, unsigned slot,
                        native_ui::Canvas &canvas) {
    using namespace battle_materials;
    if ((slot!=stats && slot!=stats+1) || text.empty()) return false;
    const auto &box = slots[slot];
    const auto cell_for = [](char32_t scalar) {
        return std::find_if(stat_glyphs.begin(),stat_glyphs.end(),
            [=](const Cell &g){ return g.scalar==scalar; });
    };
    unsigned advance = 0;
    for (const auto scalar : text) {
        const auto glyph = cell_for(scalar);
        if (glyph==stat_glyphs.end() || glyph->advance>box.width-advance) return false;
        advance += glyph->advance;
    }

    // Both stock P cells share every RGBA sample, including their edge padding.
    for (unsigned y=0; y<14; ++y) for (unsigned x=0; x<13; ++x)
        if (font.pixel(205+x,85+y)!=font.pixel(233+x,85+y)) return false;
    // The half-texel UV at a stock sprite's far edge can reach the
    // adjoining decoration in the original atlas. A font cell has no such
    // neighbor: the material is clamped to the composed text rectangle.
    native_ui::Canvas out{0,0,box.width,box.height,{},1};
    out.rgba.resize(std::size_t(out.width)*out.height);
    unsigned pen = (box.width-advance)/2;
    for (const auto scalar : text) {
        const auto glyph = cell_for(scalar);
        for (unsigned y=0; y<box.height; ++y) for (unsigned x=0; x<glyph->advance; ++x)
            out.rgba[y*out.width+pen+x]=font.pixel(glyph->x+x,85+y);
        pen += glyph->advance;
    }
    if (!reconstruct_original(out)) return false;
    canvas=std::move(out);
    return true;
}
}

