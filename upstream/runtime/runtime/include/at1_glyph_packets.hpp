#pragma once
#include "at1_glyph_cache.hpp"
#include "at1_texture_manager.hpp"
#include "at1_display_source.hpp"
#include "at1_texture_packets.hpp"

namespace ps2::at1_glyph_cache {
inline void stage(unsigned packet,unsigned index,std::uint64_t tex0,Author author) {
    require_source(author);
    constexpr auto first=at1_texture_manager::descriptors,stride=at1_texture_manager::stride;
    const auto lane=author==Author::text ? 24u : 16u;
    if(index>(kRamSize-first-stride)/stride || packet<kScratchpadBase || (packet&15u) ||
       packet>kScratchpadBase+kScratchpadSize-32 ||
       packet % ::at1::texture_packets::bank_bytes > ::at1::texture_packets::bank_bytes-32 ||
       ld64(first+index*stride+32)!=tex0)
        throw std::runtime_error("Native glyph material operands changed");
    ::at1::texture_packets::Source source{tex0};
    if(index==2 || index==3) {
        source.surface=at1_display_source::texture_descriptor(index).value;
    } else {
        const auto address=first+index*stride;
        source.image=at1_texture_manager::image_source(address);
        source.palette=at1_texture_manager::palette_source(address,tex0);
    }
    if(!::at1::texture_packets::stage(packet-kScratchpadBase+lane,source,packet-kScratchpadBase))
        throw std::runtime_error("Native glyph material publication failed");
}
inline void stage_text(unsigned packet,std::uint64_t tex0) {stage(packet,0,tex0,Author::text);}
inline void stage_record(unsigned packet,unsigned index,std::uint64_t tex0) {
    stage(packet,index,tex0,Author::record);
}
} // namespace ps2::at1_glyph_cache
