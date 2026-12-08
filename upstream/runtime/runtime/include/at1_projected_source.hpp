#pragma once

#include "at1_screen_source.hpp"
#include "at1_projected_strip.hpp"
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
    return check.matches(source_memory_revision::revision(ram_identity(),proof),[] {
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
template<class Project>
inline bool projective_strip(Cpu &c,Project project) {
    const auto record=address(c.r[17].w[0],152),sp=address(c.r[29].w[0],112);
    const auto ordinal=c.r[12].w[0];
    projected_strip::Progress progress{};
    if(ordinal)progress=projected_strip::take(projected_strip::context(),sp,record,ordinal);
    else {
        screen_source::Draw draw;
        descriptor_texture(draw,ld32(record+144));
        progress.stack=sp;progress.record=record;
        progress.texture=draw.texture;progress.lease=std::move(draw.surface_lease);
        // Preserve the source cursor register without publishing a GIF packet.
        set32(c.r[13],ld32(c.r[16].w[0])+32u);
    }
    for(;;) {
        // Execute the authenticated AOT address, conversion and VU arithmetic.
        project(c);
        auto &v=progress.vertices[progress.count++];
        v.rgba=color(record);
        ld128((c.r[14].w[0]+16u)&~15u,c.r[15]);
        v.x=c.r[15].w[0]&65535u;v.y=c.r[15].w[1]&65535u;v.z=c.r[15].w[2];
        v.s=c.vu0.vf[4].f[0];v.t=c.vu0.vf[4].f[1];v.q=c.vu0.vf[4].f[2];
        set32(c.r[12],c.r[12].w[0]+1u);
        c.r[15].d[0]=c.r[12].sd[0]<4;
        c.budget-=29;
        if(!c.r[15].d[0]){set32(c.r[13],c.r[13].w[0]+16u);break;}
        set32(c.r[13],c.r[13].w[0]+48u);
        if(c.budget<0 && preempt(c)) {
            projected_strip::save(projected_strip::context(),std::move(progress));
            c.pc=0x156cecu|kUnwind;
            return false;
        }
    }
    auto draw=make(scene_source::WorldTopology::strip,4);
    draw.textured=true;draw.blend=true;draw.fixed_uv=false;
    draw.texture=progress.texture;draw.surface_lease=std::move(progress.lease);
    if(draw.texture.surface && !draw.surface_lease)throw std::runtime_error("Saved projected surface was not restored");
    draw.vertices=progress.vertices;
    publish(c,draw);
    return true;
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
