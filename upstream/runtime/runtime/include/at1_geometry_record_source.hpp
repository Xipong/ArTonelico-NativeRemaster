#pragma once

#include "at1_capture_source.hpp"
#include "at1_screen_source.hpp"
#include "at1_texture_manager.hpp"
#include "ps2/generated.hpp"
#include <bit>

namespace ps2::geometry_record_source {
inline void authenticate() {
    constexpr auto proof=source_memory_revision::Proof::geometry_record;
    constexpr std::array<std::array<unsigned,3>,7> sources{{
        {0x135e0c,0x1c0,0x993fc8d4},{0x135fcc,0x1f0,0x99ef6710},
        {0x1361bc,0xd4,0x2844516d},{0x136290,0xf4,0xb180d8eb},
        {0x154d84,0x10c,0xba656de7},{0xa770d8,0x38,0xbf6d9a15},
        {0x9927a8,0x20,0x5a7f5bf5}}};
    static_assert([=] {
        for(const auto &[first,bytes,hash]:sources) {
            (void)hash;
            if(!(first<0x800000 ? source_memory_revision::covers_code(proof,first,bytes) :
                                 source_memory_revision::covers_data(proof,first,bytes)))return false;
        }
        return true;
    }());
    static source_memory_revision::CachedCheck check;
    if(!check.matches(source_memory_revision::revision(ram_identity(),proof),[=] {
        for(const auto &[first,bytes,expected]:sources) {
            unsigned hash=2166136261u;
            for(unsigned i=0;i<bytes;++i)hash=(hash^PS2_RAM[first+i])*16777619u;
            if(hash!=expected)return false;
        }
        return true;
    }))throw std::runtime_error("Native projected geometry record changed");
}
inline unsigned address(unsigned at,unsigned bytes) {
    at=ram_address::offset(at);
    if(!at || (at&15u) || bytes>kRamSize || at>kRamSize-bytes)
        throw std::runtime_error("Invalid source projected geometry record");
    return at;
}
inline void texture(screen_source::Draw &draw,unsigned index) {
    constexpr auto first=at1_texture_manager::descriptors,stride=at1_texture_manager::stride;
    if(index>(kRamSize-first-stride)/stride)
        throw std::runtime_error("Invalid projected geometry image descriptor");
    if(index==4) {at1_capture_source::texture(draw);return;}
    const auto descriptor=first+index*stride;
    const auto policy=ld64(descriptor+32);
    draw.texture.tex0=policy&scene_source::material_texture_fields;
    if(index==2 || index==3) {
        draw.texture.surface=at1_display_source::texture_descriptor(index).value;
        draw.surface_lease=at1_display_source::owner.current();
    } else {
        draw.texture.image=at1_texture_manager::image_source(descriptor);
        draw.texture.palette=at1_texture_manager::palette_source(descriptor,policy);
    }
    if(!::at1::hud_source::valid(draw.texture) || (draw.texture.surface && !draw.surface_lease))
        throw std::runtime_error("Projected geometry image has no native owner");
}
inline void publish(Cpu &c,const screen_source::Draw &draw) {
    const auto consume=screen_source::submit.load(std::memory_order_acquire);
    if(!consume || !consume(c,draw))throw std::runtime_error("Projected geometry record was not accepted");
}
// 12ED1C owns projection and clipping before these four leaf authors. The
// record contains finished STQ, RGBA and XYZ/fog values, not an output buffer.
// The fourth position lane suppresses its completed triangle at this boundary.
inline void geometry(Cpu &c,unsigned source,bool textured,bool fan) {
    authenticate();const unsigned count=fan?4u:3u,stride=textured?48u:32u;
    source=address(source,16+count*stride);
    screen_source::Draw draw;draw.topology=fan?scene_source::WorldTopology::fan:scene_source::WorldTopology::triangles;
    draw.count=count;draw.smooth=true;draw.fog=true;draw.blend=true;draw.fixed_uv=false;
    draw.textured=textured;draw.frame=::at1::hud_source::source_frame();
    if(textured)texture(draw,ld32(source+8));
    std::array<bool,4> emit{};
    for(unsigned i=0;i<count;++i) {
        const auto first=source+16+i*stride,color=first+(textured?16u:0u),position=color+16;
        auto &out=draw.vertices[i];
        for(unsigned j=0;j<4;++j)out.rgba|=(ld32(color+4*j)&255u)<<(8*j);
        out.x=ld32(position)&65535u;out.y=ld32(position+4)&65535u;
        out.z=(ld32(position+8)>>4)&0xffffffu;out.fog=std::uint8_t(ld32(position+12)>>4);
        if(textured) {
            out.s=std::bit_cast<float>(ld32(first));out.t=std::bit_cast<float>(ld32(first+4));
            out.q=std::bit_cast<float>(ld32(first+8));
        }
        emit[i]=!(ld32(position+12)&0x8000u);
    }
    if(!fan) {if(emit[2])publish(c,draw);return;}
    if(emit[2] && emit[3]) {publish(c,draw);return;}
    for(unsigned i=2;i<4;++i)if(emit[i]) {
        auto triangle=draw;triangle.topology=scene_source::WorldTopology::triangles;triangle.count=3;
        triangle.vertices[0]=draw.vertices[0];triangle.vertices[1]=draw.vertices[i-1];
        triangle.vertices[2]=draw.vertices[i];publish(c,triangle);
    }
}
inline void colored(Cpu &c,bool fan) {
    geometry(c,c.r[5].w[0],false,fan);
    c.budget-=fan?57:49;c.pc=c.r[31].w[0];
}
inline void test_material(Cpu &c) {
    authenticate();const auto object=address(c.r[4].w[0],744),context=c.r[5].w[0];
    if(context>1)throw std::runtime_error("Invalid projected material context");
    scene_source::WorldMaterial material;auto &out=material.values.contexts[context];
    out.fields=scene_source::WorldMaterialContext::test;out.test_value=ld64(object+680+56*context);
    const auto consume=screen_source::submit_material.load(std::memory_order_acquire);
    if(!consume || !consume(c,material))throw std::runtime_error("Projected material was not accepted");
    c.budget-=49;c.pc=c.r[31].w[0];
}
[[noreturn]] inline void retired_continuation() {
    throw std::runtime_error("Retired projected geometry output continuation");
}
} // namespace ps2::geometry_record_source
