#pragma once

#include "at1_screen_source.hpp"
#include "at1_surface_source.hpp"
#include "at1_capture_source.hpp"
#include "at1_texture_manager.hpp"
#include "ps2/generated.hpp"
#include "source_memory_revision.hpp"
#include <bit>
#include <stdexcept>

namespace ps2::projected_source {
// These seven source authors receive geometry records before the output
// transport exists. Their VU0 projector and upload callbacks still run; the
// completed positions below become owned native draws immediately.
struct Witness {unsigned first,last,hash;};
inline constexpr Witness witnesses[]{
    {0x155634,0x15573c,0xe20432da},
    {0x155b64,0x155eb8,0x2cc1657d},
    {0x156b64,0x156d74,0x5821910b},
    {0x1571b4,0x157394,0x6f93ef9f},
    {0x157fc8,0x1582e4,0xb6be7510},
    {0x15873c,0x15884c,0x45e4394c},
    {0x9927f0,0x992810,0x9a0b307e},
    {0x992870,0x9928b0,0x355268ee},
    {0x992950,0x992960,0xdf67c93c},
    {0x9929a0,0x9929c0,0x69c4b2b6},
    {0x992a50,0x992a70,0x9e71ceef},
};
static_assert([] {
    constexpr auto proof=source_memory_revision::Proof::projected_source;
    for(const auto &source:witnesses)
        if(!(source.first<0x800000 ? source_memory_revision::covers_code(proof,source.first,source.last-source.first) :
                                   source_memory_revision::covers_data(proof,source.first,source.last-source.first)))return false;
    return true;
}());
inline bool source_matches() noexcept {
    static source_memory_revision::CachedCheck check;
    constexpr auto proof=source_memory_revision::Proof::projected_source;
    return check.matches(source_memory_revision::revision(PS2_RAM,proof),[] {
        for(const auto &source:witnesses) {
            unsigned hash=2166136261u;
            for(unsigned at=source.first;at<source.last;++at)hash=(hash^PS2_RAM[at])*16777619u;
            if(hash!=source.hash)return false;
        }
        return true;
    });
}
inline void require_source() {
    if(!source_matches())throw std::runtime_error("Projected source author changed");
}
[[noreturn]] inline void retired_continuation() {
    throw std::runtime_error("Retired projected draw continuation");
}
inline unsigned address(unsigned at,unsigned bytes) {
    const auto offset=ram_address::offset(at);
    if(!offset || offset>kRamSize-bytes || (offset&15))
        throw std::runtime_error("Invalid projected source record");
    return offset;
}
inline unsigned context(unsigned value) {
    if(value>1)throw std::runtime_error("Invalid projected material context");
    return value;
}
inline unsigned color(unsigned source) {
    unsigned rgba{};
    for(unsigned i=0;i<4;++i)rgba|=(ld32(source+4*i)&255u)<<(8*i);
    return rgba;
}
inline screen_source::Vertex position(unsigned source,unsigned rgba) {
    screen_source::Vertex out;
    out.x=ld32(source)&65535u;out.y=ld32(source+4)&65535u;out.z=ld32(source+8);out.rgba=rgba;
    return out;
}
inline void fixed_uv(screen_source::Vertex &out,unsigned source) {
    out.u=ld32(source)&16383u;out.v=ld32(source+4)&16383u;
}
inline void descriptor_texture(screen_source::Draw &draw,unsigned index) {
    constexpr auto first=at1_texture_manager::descriptors,stride=at1_texture_manager::stride;
    if(index>(kRamSize-first-stride)/stride)
        throw std::runtime_error("Projected image descriptor is out of range");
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
        throw std::runtime_error("Projected image has no native owner");
}
inline void publish(Cpu &c,const screen_source::Draw &draw) {
    require_source();
    const auto submit=screen_source::submit.load(std::memory_order_acquire);
    if(!submit || !submit(c,draw))throw std::runtime_error("Projected draw was not accepted");
}
inline screen_source::Draw make(scene_source::WorldTopology topology,unsigned count) {
    screen_source::Draw draw;draw.topology=topology;draw.count=count;
    draw.frame=::at1::hud_source::source_frame();return draw;
}
inline void line(Cpu &c) {
    const auto record=address(c.r[17].w[0],68),vertices=address(c.r[29].w[0]+32,32);
    auto draw=make(scene_source::WorldTopology::lines,2);
    draw.context=context(ld32(record+64));draw.blend=true;
    for(unsigned i=0;i<2;++i)draw.vertices[i]=position(vertices+16*i,color(record+16*i));
    publish(c,draw);
}
inline void rectangle(Cpu &c) {
    const auto record=address(c.r[17].w[0],52),vertices=address(c.r[29].w[0]+32,32);
    auto draw=make(scene_source::WorldTopology::rectangle,2);
    draw.context=context(ld32(record+48));draw.fixed_uv=false;
    for(unsigned i=0;i<2;++i)draw.vertices[i]=position(vertices+16*i,color(record));
    publish(c,draw);
}
inline void color_strip(Cpu &c) {
    const auto record=address(c.r[17].w[0],80),vertices=address(c.r[29].w[0]+32,64);
    auto draw=make(scene_source::WorldTopology::strip,4);
    draw.smooth=true;draw.blend=true;draw.fixed_uv=false;
    for(unsigned i=0;i<4;++i)draw.vertices[i]=position(vertices+16*i,ld32(record+4*i));
    publish(c,draw);
}
inline void projective_strip(Cpu &c) {
    const auto record=address(c.r[17].w[0],152),vertices=address(c.r[29].w[0]+16,64);
    auto draw=make(scene_source::WorldTopology::strip,4);
    draw.textured=true;draw.blend=true;draw.fixed_uv=false;
    descriptor_texture(draw,ld32(record+144));
    const auto rgba=color(record);
    for(unsigned i=0;i<4;++i) {
        auto &out=draw.vertices[i];out=position(vertices+16*i,rgba);
        // Keep the source's integer W conversion and VU reciprocal/product,
        // including their rounding and visible VU/FPU side effects.
        c.f[0]=fp::cvt_s_w(ld32(vertices+16*i+12));
        ld128(record+16+16*i,c.vu0.vf[4]);
        set32(c.r[8],c.f[0]);c.vu0.vf[5]=c.r[8];
        vu::div(c.vu0,c.vu0.vf[0].w[3],c.vu0.vf[5].w[0]);
        vu::mulbc4<1>(c.vu0,14u,4u,4u,c.vu0.q);
        out.s=std::bit_cast<float>(c.vu0.vf[4].w[0]);
        out.t=std::bit_cast<float>(c.vu0.vf[4].w[1]);
        out.q=std::bit_cast<float>(c.vu0.vf[4].w[2]);
        c.budget-=12;
    }
    publish(c,draw);
}
inline void textured_rectangle(Cpu &c) {
    const auto record=address(c.r[17].w[0],83),vertices=address(c.r[29].w[0]+32,32);
    auto draw=make(scene_source::WorldTopology::rectangle,2);
    draw.context=context(ld8(record+82));draw.textured=true;draw.blend=true;
    descriptor_texture(draw,unsigned(std::int32_t(std::int16_t(ld16(record+80)))));
    const auto rgba=color(record);
    for(unsigned i=0;i<2;++i) {
        draw.vertices[i]=position(vertices+16*i,rgba);
        fixed_uv(draw.vertices[i],record+16+16*i);
    }
    publish(c,draw);
}
inline void surface_rectangle(Cpu &c) {
    const auto record=address(c.r[17].w[0],80),vertices=address(c.r[29].w[0]+16,32);
    auto draw=make(scene_source::WorldTopology::rectangle,2);
    draw.textured=true;draw.blend=true;at1_surface_source::texture(draw,c.r[18].d[0]);
    const auto rgba=color(record);
    for(unsigned i=0;i<2;++i) {
        draw.vertices[i]=position(vertices+16*i,rgba);
        fixed_uv(draw.vertices[i],record+16+32*i);
    }
    publish(c,draw);
}
inline void surface_strip(Cpu &c) {
    const auto record=address(c.r[19].w[0],144),vertices=address(c.r[29].w[0]+16,64);
    auto draw=make(scene_source::WorldTopology::strip,4);
    draw.textured=true;draw.blend=true;at1_surface_source::texture(draw,c.r[21].d[0]);
    const auto rgba=color(record);
    for(unsigned i=0;i<4;++i) {
        draw.vertices[i]=position(vertices+16*i,rgba);
        fixed_uv(draw.vertices[i],record+16+16*i);
    }
    publish(c,draw);
}
} // namespace ps2::projected_source
