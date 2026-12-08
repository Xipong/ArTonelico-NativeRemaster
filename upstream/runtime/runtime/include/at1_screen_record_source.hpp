#pragma once

#include "at1_screen_source.hpp"
#include "at1_display_source.hpp"
#include "at1_capture_source.hpp"
#include "at1_texture_manager.hpp"
#include "ps2/generated.hpp"

namespace ps2::screen_record_source {
inline void authenticate() {
    constexpr auto proof=source_memory_revision::Proof::screen_record;
    constexpr std::array<std::array<unsigned,3>,4> code{{
        {0x1104e8,0x264,0x442d403b},{0x111b00,0x22c,0xa507ed4a},
        {0x123068,0x140,0x24c84a83},{0x123408,0x148,0xf262627a}}};
    constexpr std::array<std::array<unsigned,2>,3> data{{
        {0x94b490,0x4442b21c},{0x94b550,0x417beb6b},{0x573ec0,0x5c2bfc2b}}};
    static_assert([=] {
        for(const auto &[first,bytes,hash]:code) {
            (void)hash;if(!source_memory_revision::covers_code(proof,first,bytes))return false;
        }
        for(const auto &[first,hash]:data) {
            (void)hash;if(!source_memory_revision::covers_data(proof,first,16))return false;
        }
        return true;
    }());
    static source_memory_revision::CachedCheck check;
    if(!check.matches(source_memory_revision::revision(ram_identity(),proof),[=] {
        for(const auto &[first,bytes,expected]:code) {
            unsigned hash=2166136261u;
            for(unsigned i=0;i<bytes;++i)hash=(hash^PS2_RAM[first+i])*16777619u;
            if(hash!=expected)return false;
        }
        for(const auto &[first,expected]:data) {
            unsigned hash=2166136261u;
            for(unsigned i=0;i<16;++i)hash=(hash^PS2_RAM[first+i])*16777619u;
            if(hash!=expected)return false;
        }
        return true;
    }))throw std::runtime_error("Native screen record source changed");
}
inline unsigned address(unsigned at,unsigned bytes) {
    at=ram_address::offset(at);
    if(!at || at>kRamSize-bytes)throw std::runtime_error("Invalid source screen record");
    return at;
}
inline unsigned color(unsigned source) {
    unsigned rgba{};for(unsigned i=0;i<4;++i)rgba|=(ld32(source+4*i)&255u)<<(8*i);return rgba;
}
inline screen_source::Draw make(scene_source::WorldTopology topology,unsigned count) {
    screen_source::Draw draw;draw.topology=topology;draw.count=count;draw.blend=true;
    draw.frame=::at1::hud_source::source_frame();return draw;
}
inline void publish(Cpu &c,const screen_source::Draw &draw) {
    authenticate();
    const auto consume=screen_source::submit.load(std::memory_order_acquire);
    if(!consume || !consume(c,draw))throw std::runtime_error("Source screen record was not accepted");
}
inline void colored_strip(Cpu &c) {
    const auto source=address(c.r[5].w[0],40);
    auto draw=make(scene_source::WorldTopology::strip,4);draw.smooth=true;draw.fixed_uv=false;
    for(unsigned i=0;i<4;++i) {
        const auto vertex=source+10*i;
        auto &out=draw.vertices[i];out.rgba=ld32(vertex);
        const auto x=std::uint64_t(std::int64_t(std::int16_t(ld16(vertex+4)))+1728)<<4;
        const auto y=std::uint64_t(std::int64_t(std::int16_t(ld16(vertex+6)))+1824)<<20;
        const auto z=std::uint64_t(std::int64_t(std::int16_t(ld16(vertex+8))))<<32;
        // The source's signed coordinate conversion precedes its final 12.4
        // components; keep the same wrap at the edge of that authored range.
        const auto position=x|y|z;
        out.x=position&65535u;out.y=position>>16&65535u;out.z=position>>32;
    }
    publish(c,draw);c.budget-=149;c.pc=c.r[31].w[0];
}
inline void textured_strip(Cpu &c) {
    const auto source=address(c.r[17].w[0],152),index=ld32(source+144);
    constexpr auto base=at1_texture_manager::descriptors,stride=at1_texture_manager::stride;
    if(index>(kRamSize-base-stride)/stride)throw std::runtime_error("Invalid source screen texture index");
    auto draw=make(scene_source::WorldTopology::strip,4);draw.textured=true;
    if(index==4)at1_capture_source::texture(draw);
    else {
        const auto descriptor=base+index*stride;
        const auto policy=ld64(descriptor+32);
        draw.texture.tex0=policy&scene_source::material_texture_fields;
        if(index==2 || index==3) {
            draw.texture.surface=at1_display_source::texture_descriptor(index).value;
            draw.surface_lease=at1_display_source::owner.current();
        } else {
            draw.texture.image=at1_texture_manager::image_source(descriptor);
            draw.texture.palette=at1_texture_manager::palette_source(descriptor,policy);
        }
    }
    if(!::at1::hud_source::valid(draw.texture) || (draw.texture.surface && !draw.surface_lease))
        throw std::runtime_error("Source screen texture has no native owner");
    const auto rgba=color(source);
    for(unsigned i=0;i<4;++i) {
        auto &out=draw.vertices[i];const auto vertex=source+16+32*i;
        out.rgba=rgba;out.u=ld32(vertex)&16383u;out.v=ld32(vertex+4)&16383u;
        out.x=ld32(vertex+16)&65535u;out.y=ld32(vertex+20)&65535u;out.z=ld32(vertex+24);
    }
    publish(c,draw);
}
inline void panel(Cpu &c) {
    const auto source=address(c.r[17].w[0],7480);
    auto draw=make(scene_source::WorldTopology::rectangle,2);draw.smooth=true;
    const auto rgba=color(source),x=ld32(source+16),y=ld32(source+20);
    draw.vertices[0].x=x&65535u;draw.vertices[0].y=y&65535u;draw.vertices[0].rgba=rgba;
    draw.vertices[1].x=(x+ld32(source+24))&65535u;
    draw.vertices[1].y=(y+ld32(source+28))&65535u;draw.vertices[1].rgba=rgba;
    publish(c,draw);
}
inline void point(Cpu &c,unsigned source,unsigned index) {
    source=address(source,7480);
    if(index>=256)throw std::runtime_error("Invalid source point index");
    auto draw=make(scene_source::WorldTopology::points,1);auto &out=draw.vertices[0];
    const auto rgba=source+48+16*index;
    out.rgba=ld32(rgba)|(ld32(rgba+4)<<8)|(ld32(rgba+8)<<16)|(ld32(rgba+12)<<24);
    const auto x=std::uint64_t(std::int64_t(std::int32_t(ld32(source+4144+8*index))));
    const auto y=std::uint64_t(std::int64_t(std::int32_t(ld32(source+4148+8*index))))<<16;
    const auto position=x|y;out.x=position&65535u;out.y=position>>16&65535u;out.z=position>>32;
    publish(c,draw);
}
[[noreturn]] inline void retired_continuation() {
    throw std::runtime_error("Retired screen record graphics continuation");
}
} // namespace ps2::screen_record_source
