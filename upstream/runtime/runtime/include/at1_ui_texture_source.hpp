#pragma once
#include "at1_display_source.hpp"
#include "at1_fmv_hooks.hpp"
#include "at1_hud_source.hpp"
#include "at1_texture_manager.hpp"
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
static_assert(source_memory_revision::covers_data(source_memory_revision::Proof::ui_quad_texture,0x968090,24));
static_assert([] {for (const auto &s:sources) if (!source_memory_revision::covers_code(s.proof,s.first,s.bytes)) return false;return true;}());
// Every writer owns its material/residency calls and complete sprite stores.
// Code writes invalidate only the corresponding cold proof.
inline bool source_matches(Writer writer=Writer::sprite) noexcept {
    const auto index=static_cast<unsigned>(writer);
    if(index>=std::size(sources))return false;
    const auto source=sources[index];
    static std::array<source_memory_revision::CachedCheck,std::size(sources)> checks;
    return checks[index].matches(source_memory_revision::revision(ram_identity(),source.proof),[source] {
        unsigned hash=2166136261u;
        for (unsigned i=0;i<source.bytes;++i) hash=(hash^PS2_RAM[source.first+i])*16777619u;
        if(source.proof==source_memory_revision::Proof::ui_quad_texture) {
            unsigned transform=2166136261u;
            for(unsigned i=0x113784;i<0x1137f4;++i)transform=(transform^PS2_RAM[i])*16777619u;
            if(transform!=0xd4f0527cu)return false;
        }
        return hash==source.hash && (source.proof!=source_memory_revision::Proof::ui_quad_texture ||
            (ld64(0x968090)==quad_tag && ld64(0x968098)==quad_regs &&
             ld32(0x9680a0)==0x45000000u && ld32(0x9680a4)==0x41800000u)) &&
            (source.proof!=source_memory_revision::Proof::ui_record_texture ||
            (ld64(0x94b530)==0x60ab400000008001ull && ld64(0x94b538)==0xffffffffff535361ull));
    });
}
inline ::at1::hud_source::TextureSource capture(std::uint32_t index,std::uint64_t tex0,Writer writer=Writer::sprite) noexcept {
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
    return renderer::at1_fmv::prepare_record_sprite(c);
}
} // namespace ps2::at1_ui_texture_source
