#pragma once
#include "at1_source_witness.hpp"

#include "at1_screen_source.hpp"
#include "at1_display_source.hpp"
#include "at1_screen_texture_source.hpp"
#include "at1_ribbon_source.hpp"
#include "ps2/generated.hpp"

namespace ps2::screen_record_source {
inline void authenticate() {
    if (!source_witness::matches(source_witness::Proof::screen_record))
        throw std::runtime_error("Native screen record source changed");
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
    // 2CEFB4 authors a 640×448 display gradient, after the world draws.
    // The other caller of this shared strip writer is not a viewport effect.
    draw.projection=(c.r[31].w[0]==0x2cf810 && source==ram_address::offset(c.r[29].w[0]) &&
        ld32(0x2cf808)==0x0c04413au && ld32(0x2cf80c)==0x03a0282du) ? screen_source::Projection::viewport : screen_source::Projection::scene;
    publish(c,draw);c.budget-=149;c.pc=c.r[31].w[0];
}
inline void textured_strip(Cpu &c) {
    const auto source=address(c.r[17].w[0],152),index=ld32(source+144);
    auto draw=make(scene_source::WorldTopology::strip,4);draw.textured=true;
    screen_source::bind_texture(draw,index);
    const auto rgba=color(source);
    for(unsigned i=0;i<4;++i) {
        auto &out=draw.vertices[i];const auto vertex=source+16+32*i;
        out.rgba=rgba;out.u=ld32(vertex)&16383u;out.v=ld32(vertex+4)&16383u;
        out.x=ld32(vertex+16)&65535u;out.y=ld32(vertex+20)&65535u;out.z=ld32(vertex+24);
    }
    ribbon_source::attach_cap(c,source,draw);
    publish(c,draw);
}
inline bool captured_strip(Cpu &c) {
    if(!screen_source::surface_index(ld32(c.r[5].w[0]+144)))return false;
    c.r[17].d[0]=c.r[5].d[0];c.budget-=10;return true;
}
inline void begin_points(Cpu &c) {
    c.r[10].d[0]=0;c.r[11].d[0]=0;c.r[15].d[0]=c.r[17].d[0];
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
} // namespace ps2::screen_record_source
