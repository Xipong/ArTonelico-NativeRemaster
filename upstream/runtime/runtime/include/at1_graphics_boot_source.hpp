#pragma once
#include "at1_source_witness.hpp"

#include "at1_game_cadence.hpp"

#include "at1_display_source.hpp"
#include "at1_screen_source.hpp"
#include "ps2/memory.hpp"
#include "source_memory_revision.hpp"
#include <span>
#include <stdexcept>

namespace ps2::graphics_boot_source {
using Guard = source_witness::Guard;
using Binding = source_witness::Binding<source_witness::Proof::graphics_boot>;

inline bool source_matches(const Binding &binding) noexcept {
    return binding.matches();
}
inline void require_source(const Binding &binding) {
    if(!source_matches(binding))throw std::runtime_error("Native graphics boot source changed");
}

// 1064CC enables IIP, TME, FGE, ABE and AA1 in the boot call to 335D08.
// HiP Common uses the fog and blend bits when it prepares model primitives.
inline unsigned model_attributes() {
    constexpr auto proof=source_memory_revision::Proof::graphics_boot;
    struct Span {unsigned first,bytes,hash;};
    static constexpr Span spans[]={{0x1064cc,0x24,0x778b23ee},{0x335d08,0x128,0x0a3989b1}};
    static_assert(source_memory_revision::covers_code(proof,spans[0].first,spans[0].bytes));
    static_assert(source_memory_revision::covers_code(proof,spans[1].first,spans[1].bytes));
    static source_memory_revision::CachedCheck check;
    if(!check.matches(source_memory_revision::revision(ram_identity(),proof),[] {
        for(const auto &span:spans) {
            unsigned hash=ram_source_hash(span.first,span.bytes);
            if(hash!=span.hash)return false;
        }
        return true;
    }))throw std::runtime_error("Native model boot policy changed");
    return 0xf8u;
}

inline unsigned source_object(const Cpu &c,unsigned reg) {
    const auto value=c.r[reg].d[0];
    const auto object=ram_address::offset(std::uint32_t(value));
    if(value!=std::uint32_t(value) || !object || (object&15u) || object>kRamSize-104 ||
       ld16(object+52)!=640 || ld16(object+54)!=448 || ld16(object+56)!=1 ||
       ld16(object+58)!=1 || ld16(object+60)!=1 || ld16(object+62)!=58)
        throw std::runtime_error("Native graphics boot display object changed");
    return object;
}

// Render state and surfaces have explicit native owners. The old VRAM pool,
// command buffers and SDK contexts are absent from this initialization.
inline void prepare(Cpu &c,const Binding &binding) {
    require_source(binding);(void)source_object(c,18);
    if(c.r[19].d[0]!=0xade670)
        throw std::runtime_error("Native graphics boot caller changed");
    // Account for the 83 instructions of the ready source caller path.
    // Discarded SDK allocation, command building and waits have no owner.
    c.budget-=83;
}
inline void initialize(Cpu &c,const Binding &binding) {
    require_source(binding);(void)source_object(c,18);
    if(c.r[19].d[0]!=0xade670)
        throw std::runtime_error("Native graphics boot caller changed");
    using Values=scene_source::WorldMaterialValues;
    using Context=scene_source::WorldMaterialContext;
    scene_source::WorldMaterial material;
    auto &values=material.values;
    values.fields=Values::texture_alpha|Values::fog_color;
    values.texture_alpha_value=0x8000008080ull;
    values.fog_color_value=0x191919;
    auto &local=values.contexts[0];
    local.fields=Context::clamp|Context::filter|Context::test|Context::blend;
    local.clamp_value=0x60;local.filter_value=5;local.test_value=0x70000;local.blend_value=0x44;
    const auto submit=screen_source::submit_material.load(std::memory_order_acquire);
    if(!submit || !submit(c,material))throw std::runtime_error("Native graphics boot material was not accepted");
    // This runs after the real SetGsCrt reset. The original owner continues
    // with its field wait, timer, counters and the two native publications.
}
inline void begin_frame(Cpu &c,const Binding &binding) {
    require_source(binding);const auto object=source_object(c,16);
    // The timer is gameplay synchronization. The clear quad and its mutable
    // RAM envelope disappeared; publish reads clear policy from this object.
    at1_game_cadence::begin_scene();
    c.r[4].d[0]=0xade670;
    c.budget-=ld32(object+80) ? 23:12;
}
inline void allocation_entry(Cpu &c) {st32(c.r[18].w[0]+64,0);}
inline void finish_initialization(Cpu &c) {st32(c.r[18].w[0]+100,0);}
inline void surface_descriptor(Cpu &c) {
    c.r[6].d[0]=0;c.r[5].sd[0]=std::int16_t(ld16(c.r[17].w[0]+60));
    c.r[4].d[0]=c.r[16].d[0];c.r[7].d[0]=640;
    c.budget-=((c.r[15].w[0]&1u)^(c.r[16].w[0]==3u))?13:14;
}
}
