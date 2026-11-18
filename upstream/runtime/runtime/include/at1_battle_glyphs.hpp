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
    canvas=std::move(out);
    return true;
}
}
