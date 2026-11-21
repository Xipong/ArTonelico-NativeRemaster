#pragma once
#include "at1_atlas_dma.hpp"
#include "ps2/memory.hpp"

namespace ps2::at1_qmap_atlas {
// Only invoked after the last original store of the authenticated 15c33c
// PACKED writer, not on its common (also reachable by culling) epilogue label.
inline void written_quad(const Cpu &c) noexcept {
#ifndef PS2_LIVE_EE
    if(!atlas_dma::consumer)return;
    const auto *ram=PS2_RAM;
    using atlas_dma::word;
    const auto span=[](std::uint32_t p,unsigned n){return p && p<=kRamSize-n;};
    const auto sp=c.r[29].w[0], display=c.r[17].w[0], data=c.r[16].w[0];
    if(!span(sp,288)||!span(display,52)||!span(data,68)||
       word<std::uint32_t>(ram+sp+280)!=0x15f7b0u) return;
    // Saved s0 is the real 15f730 owner slot, not the flattened quad data.
    const auto slot=word<std::uint32_t>(ram+sp+256);
    if(!span(slot,40)||ram[slot+32]!=1||word<std::uint32_t>(ram+slot+36)!=data)return;
    const auto descriptor=word<std::uint32_t>(ram+slot);
    if(!span(descriptor,16)||word<std::uint32_t>(ram+descriptor+12)!=50)return;
    const auto index=word<std::int16_t>(ram+descriptor+8);
    const auto record=std::int64_t(word<std::uint32_t>(ram+descriptor))+std::int64_t(index)*20;
    if(index<0 || record<=0 || record>kRamSize-20)return;
    const auto *p=ram+record;
    // The resolved texture handle in the flattened quad must still be the
    // handle copied by the original type-50 initializer (161470 body).
    if(word<std::uint16_t>(p)!=word<std::uint16_t>(ram+data+64))return;
    const atlas_dma::Cell cell{word<std::uint16_t>(p+2),word<std::uint16_t>(p+4),
                               word<std::uint16_t>(p+6),word<std::uint16_t>(p+8)};
    if(cell.left>cell.right || cell.top>cell.bottom ||
       word<std::uint16_t>(p+10)!=cell.right-cell.left+1 ||
       word<std::uint16_t>(p+12)!=cell.bottom-cell.top+1)return;
    const auto end=word<std::uint32_t>(ram+display), begin=word<std::uint32_t>(ram+display+4);
    if((begin&15)||!span(begin,atlas_dma::quad_bytes)||end<begin+atlas_dma::quad_bytes ||
       end-begin>atlas_dma::bank_bytes || end>kRamSize)return;
    const auto at=end-atlas_dma::quad_bytes;
    // No yields/foreign calls between the original stores and this hook.
    // Validate the actual packet, not the UV extrema as an ownership guess.
    atlas_dma::stage(at,std::span<const std::uint8_t,atlas_dma::quad_bytes>(ram+at,atlas_dma::quad_bytes),cell);
#else
    (void)c;
#endif
}
}
