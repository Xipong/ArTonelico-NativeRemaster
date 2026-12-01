#pragma once

#include "at1_display_source.hpp"
#include "at1_screen_source.hpp"
#include "ps2/memory.hpp"
#include "source_memory_revision.hpp"
#include <cstring>
#include <span>
#include <stdexcept>

namespace ps2::graphics_boot_source {
struct Guard { unsigned address{};std::span<const std::uint8_t> bytes; };
struct Binding { std::span<const Guard> guards; };

inline bool source_matches(const Binding &binding) noexcept {
    static source_memory_revision::CachedCheck check;
    static const Guard *identity{};
    static std::size_t count{};
    if(identity!=binding.guards.data() || count!=binding.guards.size()) {
        check={};identity=binding.guards.data();count=binding.guards.size();
    }
    constexpr auto proof=source_memory_revision::Proof::graphics_boot;
    return check.matches(source_memory_revision::revision(PS2_RAM,proof),[&] {
        if(binding.guards.empty())return false;
        for(const auto &guard:binding.guards) {
            const auto bytes=guard.bytes.size();
            if(!bytes || bytes>kRamSize || guard.address>kRamSize-bytes ||
               !source_memory_revision::covers_code(proof,guard.address,bytes) ||
               std::memcmp(PS2_RAM+guard.address,guard.bytes.data(),bytes))return false;
        }
        return true;
    });
}
inline void require_source(const Binding &binding) {
    if(!source_matches(binding))throw std::runtime_error("Native graphics boot source changed");
}

// 1064CC is the sole caller of 335D08. The immutable source policy enables
// interpolation and texturing for prepared models. It is not a mutable SDK
// context, an emulated register, or a remembered result of graphics commands.
inline unsigned model_attributes() {
    constexpr auto proof=source_memory_revision::Proof::graphics_boot;
    struct Span {unsigned first,bytes,hash;};
    static constexpr Span spans[]={{0x1064cc,0x24,0x778b23ee},{0x335d08,0x128,0x0a3989b1}};
    static_assert(source_memory_revision::covers_code(proof,spans[0].first,spans[0].bytes));
    static_assert(source_memory_revision::covers_code(proof,spans[1].first,spans[1].bytes));
    static source_memory_revision::CachedCheck check;
    if(!check.matches(source_memory_revision::revision(PS2_RAM,proof),[] {
        for(const auto &span:spans) {
            unsigned hash=2166136261u;
            for(unsigned i=0;i<span.bytes;++i)hash=(hash^PS2_RAM[span.first+i])*16777619u;
            if(hash!=span.hash)return false;
        }
        return true;
    }))throw std::runtime_error("Native model boot policy changed");
    return 24u;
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
    st32(0x10000000,0);
    c.r[4].d[0]=0xade670;
    c.budget-=ld32(object+80) ? 23:12;
}
[[noreturn]] inline void retired_continuation() {
    throw std::runtime_error("Retired graphics SDK continuation has no native owner");
}
}
