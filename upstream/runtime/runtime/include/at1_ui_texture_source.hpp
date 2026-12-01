#pragma once
#include "at1_display_source.hpp"
#include "at1_fmv_hooks.hpp"
#include "at1_hud_packets.hpp"
#include "at1_texture_manager.hpp"
#include "at1_texture_packets.hpp"
#include "at1_window_ui.hpp"
#include "ps2/cpu.hpp"
#include "source_memory_revision.hpp"

namespace ps2::at1_ui_texture_source {
enum class Writer : unsigned { sprite, stretched, mirrored, tiled, burst, quad, record_sprite };
struct Source {unsigned first,bytes,hash;source_memory_revision::Proof proof;};
inline constexpr Source sources[]{
    {0x1147e8,0x240,0xed6e6f28,source_memory_revision::Proof::ui_texture},
    {0x114ccc,0x278,0x65ff0902,source_memory_revision::Proof::ui_stretched_texture},
    {0x11449c,0x284,0x73396676,source_memory_revision::Proof::ui_mirrored_texture},
    {0x11fdd0,0x1154,0x49d34a2e,source_memory_revision::Proof::ui_tiled_texture},
    {0x115a28,0x294,0xb90b1810,source_memory_revision::Proof::ui_burst_texture},
    {0x113e98,0x604,0x2f9fae05,source_memory_revision::Proof::ui_quad_texture},
    {0x111844,0x1ac,0x710fa58d,source_memory_revision::Proof::ui_record_texture},
};
inline constexpr std::uint64_t quad_tag=0xa0aa400000008001ull,quad_regs=0xffffff5353535316ull;
static_assert(source_memory_revision::covers_data(source_memory_revision::Proof::ui_quad_texture,0x968090,16));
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
        return hash==source.hash && (source.proof!=source_memory_revision::Proof::ui_quad_texture ||
            (ld64(0x968090)==quad_tag && ld64(0x968098)==quad_regs)) &&
            (source.proof!=source_memory_revision::Proof::ui_record_texture ||
            (ld64(0x94b530)==0x60ab400000008001ull && ld64(0x94b538)==0xffffffffff535361ull));
    });
}
inline ::at1::hud_packets::TextureSource capture(std::uint32_t index,std::uint64_t tex0,Writer writer=Writer::sprite) noexcept {
    constexpr auto first=at1_texture_manager::descriptors, stride=at1_texture_manager::stride;
    if (index>(kRamSize-first-stride)/stride || !source_matches(writer)) return {};
    const auto descriptor=first+stride*index;
    if (ld64(descriptor+32)!=tex0) return {};
    if (index==2 || index==3)
        return {tex0,{}, {},at1_display_source::texture_descriptor(index).value};
    return {tex0,at1_texture_manager::image_source(descriptor),at1_texture_manager::palette_source(descriptor,tex0)};
}
inline bool prepare_record_sprite(Cpu &c) {
    if(c.r[31].w[0]!=0x14d554)return false;
    if(!source_matches(Writer::record_sprite))
        throw std::runtime_error("Native movie record writer changed");
    return gs::at1_fmv::prepare_record_sprite(c);
}
// 111844 is the shared record sprite writer used by movies, title strips and
// ordinary source records. Capture the descriptor before the writer reuses
// r14 as its packet cursor. The seven-qword PACKED packet places TEX0 at +32.
inline void stage_record_sprite(const Cpu &c) {
    constexpr auto first=at1_texture_manager::descriptors,stride=at1_texture_manager::stride;
    const auto descriptor=c.r[14].w[0],colors=c.r[13].w[0];
    if(descriptor<first || (descriptor-first)%stride ||
       colors<kScratchpadBase+16 || colors>kScratchpadBase+kScratchpadSize-96 || (colors&15u))
        throw std::runtime_error("Invalid source record sprite material");
    const auto source=capture((descriptor-first)/stride,c.r[15].d[0],Writer::record_sprite);
    if(!source || !::at1::texture_packets::stage(colors-kScratchpadBase+16,source,colors-kScratchpadBase-16))
        throw std::runtime_error("Source record sprite material publication failed");
}
// 11404C has completed this material write before reusing r18 as its packet
// pointer. Capture the selected source index here; both triangles inherit
// the same ordered material, including rotated and unequal-depth quads.
inline void stage_quad_material(const Cpu &c) noexcept {
    const auto packet=c.r[13].w[0];
    if(packet<kScratchpadBase || packet>kScratchpadBase+kScratchpadSize-176 || (packet&15u) ||
       packet % ::at1::texture_packets::bank_bytes > ::at1::texture_packets::bank_bytes-176)return;
    const auto source=capture(c.r[18].w[0],ld64(packet+16),Writer::quad);
    if(source)::at1::texture_packets::stage(packet-kScratchpadBase+16,source,packet-kScratchpadBase);
}
inline void stage_sprite(const Cpu &c,std::uint32_t packet,std::uint32_t index,Writer writer) noexcept {
    namespace hud=::at1::hud_packets;
    if (!hud::enabled.load(std::memory_order_acquire) ||
        packet<kScratchpadBase || packet>kScratchpadBase+kScratchpadSize-80 ||
        (packet&15) || packet%hud::bank_bytes>hud::bank_bytes-80 ||
        ld64(packet)!=hud::burst_fill_tag || ld64(packet+8)!=hud::burst_fill_regs || ld64(packet+16)!=0x156) return;
    const auto texture=capture(index,ld64(packet+24),writer);
    if (!texture) return;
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
struct Tile {
    unsigned header{},tuple{};
    ::at1::hud_packets::TextureSource texture{};
};
// 11FDD0's three material authors keep different live registers: the fill
// keeps its source record in r21; horizontal/vertical strips keep the index
// in r21/r20. Width, tile ordinal and GS placement are never image identity.
inline Tile tile(const Cpu &c,unsigned writer) noexcept {
    namespace hud=::at1::hud_packets;
    if(writer<3 || writer>5 || !source_matches(Writer::tiled))return {};
    const auto header=c.r[writer==3?12:13].w[0];
    const auto tuple=c.r[writer==3?13:15].w[0]+64;
    if(header<kScratchpadBase || header>kScratchpadBase+kScratchpadSize-96 || (header&15) ||
       tuple<header+64 || tuple>kScratchpadBase+kScratchpadSize-32 || (tuple-header-64)%32 ||
       header/hud::bank_bytes!=tuple/hud::bank_bytes || tuple%hud::bank_bytes>hud::bank_bytes-32 ||
       ld64(header)!=hud::tile_material_tag || ld64(header+8)!=hud::tile_material_regs || ld64(header+16)!=0x156 ||
       (ld64(header+48)&~0x7fffull)!=hud::tile_tag || ld64(header+56)!=hud::tile_regs) return {};
    const auto count=unsigned(ld64(header+48)&0x7fff);
    if(!count || count>(hud::bank_bytes-64-header%hud::bank_bytes)/32 || tuple>=header+64+count*32)return {};
    auto index=c.r[writer==5?20:21].w[0];
    if(writer==3) {
        if(index>kRamSize-2)return {};
        index=ld16(index);
    }
    return {header,tuple,capture(index,ld64(header+24),Writer::tiled)};
}
inline void stage_tile(const Cpu &c,const Tile &tile) noexcept {
    namespace hud=::at1::hud_packets;
    if(!tile.texture)return;
    hud::SpritePacket bytes{};
    const auto header=tile.header-kScratchpadBase,tuple=tile.tuple-kScratchpadBase;
    std::memcpy(bytes.data(),scratch_bytes(header,32),32);
    std::memcpy(bytes.data()+32,scratch_bytes(header+48,16),16);
    std::memcpy(bytes.data()+48,scratch_bytes(tuple,32),32);
    hud::Vertex v{};
    v.owner=c.r[29].w[0];v.frame=hud::source_frame();v.texture=tile.texture;
    v.display=::at1::window_ui::display();
    hud::stage_tile(v,header,tuple,bytes);
}
} // namespace ps2::at1_ui_texture_source
