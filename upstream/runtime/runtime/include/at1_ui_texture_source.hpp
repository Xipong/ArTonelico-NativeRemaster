#pragma once
#include "at1_hud_packets.hpp"
#include "at1_texture_manager.hpp"
#include "at1_window_ui.hpp"
#include "ps2/cpu.hpp"
#include "source_memory_revision.hpp"

namespace ps2::at1_ui_texture_source {
enum class Writer : unsigned { sprite, stretched, mirrored };
struct Source {unsigned first,bytes,hash;source_memory_revision::Proof proof;};
inline constexpr Source sources[]{
    {0x1147e8,0x240,0xed6e6f28,source_memory_revision::Proof::ui_texture},
    {0x114ccc,0x278,0x65ff0902,source_memory_revision::Proof::ui_stretched_texture},
    {0x11449c,0x284,0x73396676,source_memory_revision::Proof::ui_mirrored_texture},
};
static_assert([] {for (const auto &s:sources) if (!source_memory_revision::covers_code(s.proof,s.first,s.bytes)) return false;return true;}());
// Every writer owns its material/residency calls and complete sprite stores.
// Code writes invalidate only the corresponding cold proof.
inline bool source_matches(Writer writer=Writer::sprite) noexcept {
    const auto index=static_cast<unsigned>(writer);
    if(index>=std::size(sources))return false;
    const auto source=sources[index];
    static std::array<source_memory_revision::CachedCheck,std::size(sources)> checks;
    return checks[index].matches(source_memory_revision::revision(PS2_RAM,source.proof),[source] {
        unsigned hash=2166136261u;
        for (unsigned i=0;i<source.bytes;++i) hash=(hash^PS2_RAM[source.first+i])*16777619u;
        return hash==source.hash;
    });
}
inline ::at1::hud_packets::TextureSource capture(std::uint32_t index,std::uint64_t tex0,Writer writer=Writer::sprite) noexcept {
    constexpr auto first=at1_texture_manager::descriptors, stride=at1_texture_manager::stride;
    if (index>(kRamSize-first-stride)/stride || !source_matches(writer)) return {};
    const auto descriptor=first+stride*index;
    if (ld64(descriptor+32)!=tex0) return {};
    return {tex0,{descriptor,0,0},at1_texture_manager::palette_source(descriptor,tex0)};
}
inline void stage_sprite(const Cpu &c,std::uint32_t packet,std::uint32_t index,Writer writer) noexcept {
    namespace hud=::at1::hud_packets;
    if (!hud::enabled.load(std::memory_order_acquire) ||
        packet<kScratchpadBase || packet>kScratchpadBase+kScratchpadSize-80 ||
        (packet&15) || packet%hud::bank_bytes>hud::bank_bytes-80 ||
        ld64(packet)!=hud::burst_fill_tag || ld64(packet+8)!=hud::burst_fill_regs || ld64(packet+16)!=0x156) return;
    const auto texture=capture(index,ld64(packet+24),writer);
    if (!texture.image) return;
    const auto offset=packet-kScratchpadBase;
    hud::SpritePacket bytes{};
    std::memcpy(bytes.data(),scratch_bytes(offset,bytes.size()),bytes.size());
    const auto stamp=scratch_revision::snapshot80(offset);
    hud::Vertex v{};
    v.owner=c.r[29].w[0];v.family=hud::Family::source_sprite;v.frame=hud::source_frame();
    v.display=::at1::window_ui::display();v.texture=texture;
    for (const auto lane:{48u,64u}) {
        v.offset=offset+lane;v.original=v.actual=ld64(packet+lane);
        hud::stage(v,stamp,&bytes);
    }
}
} // namespace ps2::at1_ui_texture_source
