#pragma once

#include "at1_hud_source.hpp"

namespace ps2::sprite_palette_source {
inline void bind(::at1::hud_source::TextureSource &texture,unsigned sprite_flags) {
    auto &palette=texture.palette;
    if(palette && palette.order==scene_source::PaletteSource::Order::linear &&
       ((texture.tex0>>51)&15u)==2u) {
        // 113DF8 selects a signed remainder from the sprite's packed flags.
        // On first use its pre-residency palette-count gate may see an
        // unloaded descriptor; the draw then sees the normalized CSM2
        // texture, but the shared COV latch still belongs to another draw.
        // Only use this for authors with an explicit sprite operand.
        palette.row=unsigned(std::int16_t(sprite_flags)%256)&1023u;
    }
}
}
