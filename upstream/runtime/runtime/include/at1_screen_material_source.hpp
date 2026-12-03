#pragma once

#include "at1_display_source.hpp"
#include "at1_screen_source.hpp"
#include "ps2/mmi.hpp"
#include <algorithm>
#include <cstring>
#include <span>
#include <stdexcept>

namespace ps2::screen_material_source {
using Values=scene_source::WorldMaterialValues;
using Context=scene_source::WorldMaterialContext;
constexpr unsigned material_cache=0xc26520;

struct Guard {
    unsigned address{};
    std::span<const std::uint8_t> bytes;
    bool data{};
};
struct Binding {std::span<const Guard> guards;};

inline bool source_matches(const Binding &binding) noexcept {
    static source_memory_revision::CachedCheck check;
    static const Guard *identity{};
    static std::size_t count{};
    if(identity!=binding.guards.data() || count!=binding.guards.size()) {
        check={};identity=binding.guards.data();count=binding.guards.size();
    }
    constexpr auto proof=source_memory_revision::Proof::screen_material;
    return check.matches(source_memory_revision::revision(PS2_RAM,proof),[&] {
        if(binding.guards.empty())return false;
        for(const auto &guard:binding.guards) {
            const auto bytes=guard.bytes.size();
            if(!bytes || bytes>kRamSize || guard.address>kRamSize-bytes ||
               !(guard.data ? source_memory_revision::covers_data(proof,guard.address,bytes) :
                              source_memory_revision::covers_code(proof,guard.address,bytes)) ||
               std::memcmp(PS2_RAM+guard.address,guard.bytes.data(),bytes))return false;
        }
        return true;
    });
}
inline void require_source(const Binding &binding) {
    if(!source_matches(binding))throw std::runtime_error("Native screen material source changed");
}
inline unsigned context(const Cpu &c) {
    if(c.r[5].d[0]>1)throw std::runtime_error("Invalid source material context");
    return c.r[5].w[0];
}
inline unsigned address(unsigned at,unsigned bytes) {
    const auto offset=ram_address::offset(at);
    if(!offset || offset>kRamSize-bytes)throw std::runtime_error("Invalid screen source memory");
    return offset;
}
// Preserve the source ABI and its saved-register stores. The old scratch
// envelope and cursor/count bookkeeping have no native owner and disappear.
// Volatile registers that held an output-buffer address are not source data.
inline void save_frame(const Cpu &c,unsigned bytes,unsigned saved) {
    const auto sp=address(c.r[29].w[0],1);
    if(sp<bytes || (sp&15))throw std::runtime_error("Invalid screen source stack");
    for(unsigned i=0;i<saved;++i)st64(sp-bytes+16+8*i,c.r[16+i].d[0]);
    st64(sp-bytes+16+8*saved,c.r[31].d[0]);
}
inline void returned(Cpu &c,unsigned cycles) {
    c.budget-=std::int32_t(cycles);c.pc=c.r[31].w[0];
}
inline unsigned cache_context(Cpu &c,unsigned index) {
    mmi::mult(c,0,index,60);
    c.r[14].d[0]=material_cache+index*60;
    c.r[15].d[0]=material_cache;
    return material_cache+index*60;
}
inline void publish(Cpu &c,const scene_source::WorldMaterial &material) {
    const auto submit=screen_source::submit_material.load(std::memory_order_acquire);
    if(!submit || !submit(c,material))
        throw std::runtime_error("Native screen material was not accepted");
}
inline std::uint64_t depth_policy(bool masked) {
    const auto &resources=at1_display_source::owner.current();
    if(!resources || resources->epoch!=scene_source::world_epoch.load(std::memory_order_acquire))
        throw std::runtime_error("Source depth material has no native display lifetime");
    using Format=::at1::display_resources::DepthFormat;
    unsigned format{};
    switch(resources->spec.depth) {
    case Format::unsigned32:format=0;break;
    case Format::unsigned24:format=1;break;
    case Format::unsigned16:format=2;break;
    default:throw std::runtime_error("Invalid native display depth precision");
    }
    return (std::uint64_t(format)<<24)|(std::uint64_t(masked)<<32);
}

inline void texture_alpha(Cpu &c,const Binding &binding) {
    require_source(binding);
    const auto alpha0=c.r[5].w[0],alpha1=c.r[6].w[0],transparent=c.r[7].w[0];
    scene_source::WorldMaterial material;
    material.values.fields=Values::texture_alpha;
    material.values.texture_alpha_value=std::uint32_t(alpha0+(transparent<<15))|
        (std::uint64_t(alpha1)<<32);
    save_frame(c,64,4);publish(c,material);
    st32(material_cache,alpha0);st32(material_cache+4,alpha1);st32(material_cache+8,transparent);
    c.r[14].d[0]=material_cache;c.r[15].d[0]=0xc20000;
    returned(c,48);
}
inline void fog_color(Cpu &c,const Binding &binding) {
    require_source(binding);
    const auto r=c.r[5].w[0]&255,g=c.r[6].w[0]&255,b=c.r[7].w[0]&255;
    scene_source::WorldMaterial material;
    material.values.fields=Values::fog_color;material.values.fog_color_value=r|(g<<8)|(b<<16);
    save_frame(c,64,4);publish(c,material);c.r[14].d[0]=b<<16;returned(c,45);
}
inline void palette_window(Cpu &c,const Binding &binding) {
    require_source(binding);
    const auto row=c.r[5].w[0];
    scene_source::WorldMaterial material;
    material.values.fields=Values::palette_window;
    material.values.palette_window_value=1ull|(std::uint64_t(row&1023)<<12);
    save_frame(c,48,2);publish(c,material);
    st32(material_cache+20,row);c.r[13].d[0]=0xffffffffffc00fffull;
    c.r[14].d[0]=std::uint64_t(row&1023)<<12;c.r[15].d[0]=0xc20000;
    returned(c,48);
}
inline void clamp(Cpu &c,const Binding &binding) {
    require_source(binding);const auto index=context(c);
    scene_source::WorldMaterial material;auto &out=material.values.contexts[index];
    out.fields=Context::clamp;
    out.clamp_value=std::uint64_t(c.r[6].w[0])|(std::uint64_t(c.r[7].w[0])<<2)|
        (std::uint64_t(c.r[8].w[0])<<4)|(std::uint64_t(c.r[9].w[0])<<14)|
        (std::uint64_t(c.r[10].w[0])<<24)|(c.r[11].d[0]<<34);
    save_frame(c,96,8);publish(c,material);
    const auto cache=cache_context(c,index);
    for(unsigned i=0;i<6;++i)st32(cache+60+4*i,c.r[6+i].w[0]);
    returned(c,83);
}
inline void filter(Cpu &c,const Binding &binding) {
    require_source(binding);const auto index=context(c);
    scene_source::WorldMaterial material;auto &out=material.values.contexts[index];
    out.fields=Context::filter;out.filter_value=(c.r[6].d[0]<<5)|(c.r[6].d[0]<<6);
    save_frame(c,48,3);publish(c,material);
    st32(cache_context(c,index)+40,c.r[6].w[0]);returned(c,47);
}
inline void publish_blend(Cpu &c,unsigned index,unsigned mode,std::uint32_t fixed_alpha) {
    // The pinned source table contains the named presets and the complete
    // artistic blend combinations. Its padding is not another preset.
    if(mode>=63)throw std::runtime_error("Invalid source blend selection");
    scene_source::WorldMaterial material;auto &out=material.values.contexts[index];
    out.fields=Context::blend;
    out.blend_value=ld32(0x94b1e0+mode*4)|(std::uint64_t(fixed_alpha)<<32);
    publish(c,material);
    const auto cache=material_cache+index*60;
    st32(cache+44,mode);st32(cache+48,fixed_alpha);
}
inline void blend(Cpu &c,const Binding &binding) {
    require_source(binding);const auto index=context(c),mode=c.r[6].w[0];
    save_frame(c,64,4);
    publish_blend(c,index,mode,c.r[7].w[0]);
    cache_context(c,index);returned(c,53);
}
inline std::uint64_t signed_word(unsigned at) {
    return std::uint64_t(std::int64_t(std::int32_t(ld32(at))));
}
inline void test_depth(Cpu &c,const Binding &binding) {
    require_source(binding);const auto index=context(c);
    const auto gp=address(c.r[28].w[0],1);
    if(gp<32088)throw std::runtime_error("Invalid source material globals");
    const auto mode=c.r[6].d[0];
    const auto alpha_destination=(signed_word(gp-32084)<<14)|(signed_word(gp-32080)<<15);
    scene_source::WorldMaterial material;auto &out=material.values.contexts[index];
    out.fields=Context::test|Context::depth_policy;
    out.test_value=alpha_destination|(mode ? (signed_word(gp-32088)<<4)|(mode<<17)|0x1100bull : 0x30000ull);
    out.depth_value=depth_policy(!mode);
    save_frame(c,48,3);publish(c,material);
    const auto cache=cache_context(c,index);
    st32(cache+56,c.r[6].w[0]);st32(cache+52,!mode);c.r[13].d[0]=!mode;
    returned(c,mode ? 67:59);
}
inline void depth_write(Cpu &c,const Binding &binding) {
    require_source(binding);const auto index=context(c);
    scene_source::WorldMaterial material;auto &out=material.values.contexts[index];
    out.fields=Context::depth_policy;out.depth_value=depth_policy(c.r[6].d[0]!=0);
    save_frame(c,48,3);publish(c,material);
    st32(cache_context(c,index)+52,c.r[6].w[0]);returned(c,c.r[6].d[0] ? 48:47);
}
inline void scissor(Cpu &c,const Binding &binding) {
    require_source(binding);const auto index=context(c);
    const auto gp=address(c.r[28].w[0],1);
    if(gp<32076)throw std::runtime_error("Invalid source scissor globals");
    const std::uint64_t left=std::max(c.r[6].sd[0],std::int64_t(std::int32_t(ld32(gp-32076))));
    const std::uint64_t top=std::max(c.r[7].sd[0],std::int64_t(std::int32_t(ld32(gp-32072))));
    const std::uint64_t right=std::min(c.r[8].sd[0],std::int64_t(std::int32_t(ld32(gp-32068))));
    const std::uint64_t bottom=std::min(c.r[9].sd[0],std::int64_t(std::int32_t(ld32(gp-32064))));
    scene_source::WorldMaterial material;auto &out=material.values.contexts[index];
    out.fields=Context::scissor;out.scissor_value=left|(right<<16)|(top<<32)|(bottom<<48);
    save_frame(c,80,6);publish(c,material);
    const auto cache=cache_context(c,index);
    st32(cache+24,left);st32(cache+28,top);st32(cache+32,right);st32(cache+36,bottom);
    returned(c,74);
}

// 10EE70 owns an untextured alpha-blended line with two signed source points.
// The two active callers pass this 16-byte source record, never a GPU buffer.
inline void line(Cpu &c,const Binding &binding) {
    require_source(binding);const auto source=address(c.r[5].w[0],16);
    screen_source::Draw draw;
    draw.topology=scene_source::WorldTopology::lines;draw.count=2;draw.blend=true;draw.fixed_uv=false;
    const auto rgba=ld32(source);
    for(unsigned i=0;i<2;++i) {
        const auto at=source+4+i*6;
        const auto x=std::uint32_t(std::int32_t(std::int16_t(ld16(at)))+1728);
        const auto y=std::uint32_t(std::int32_t(std::int16_t(ld16(at+2)))+1824);
        const auto z=std::uint32_t(std::int32_t(std::int16_t(ld16(at+4))));
        // Keep the source's unsigned shifts and combined lane wrap. A
        // coordinate crossing a lane is part of the authored clipping input.
        const auto xyz=(std::uint64_t(std::int64_t(std::int32_t(x)))<<4)|
            (std::uint64_t(std::int64_t(std::int32_t(y)))<<20)|(std::uint64_t(z)<<32);
        auto &v=draw.vertices[i];v.x=xyz&65535;v.y=(xyz>>16)&65535;v.z=xyz>>32;v.rgba=rgba;v.q=0;
    }
    draw.material.fields=Values::color;draw.material.color_value=rgba;
    draw.frame=::at1::hud_source::source_frame();
    const auto submit=screen_source::submit.load(std::memory_order_acquire);
    save_frame(c,48,2);
    if(!submit || !submit(c,draw))throw std::runtime_error("Native source line was not accepted");
    returned(c,75);
}
[[noreturn]] inline void retired_continuation() {
    throw std::runtime_error("Retired screen source transport continuation");
}
} // namespace ps2::screen_material_source
