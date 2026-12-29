#pragma once
#include "ps2/vertex_channels.hpp"

#include "at1_screen_texture_source.hpp"
#include "at1_sprite_palette_source.hpp"
#include "at1_display_source.hpp"
#include "at1_screen_source.hpp"
#include "ps2/cpu.hpp"
#include "ps2/memory.hpp"
#include "at1_source_witness.hpp"
#include <bit>
#include <stdexcept>

namespace ps2::at1_ui_leaf_source {
inline void require(bool valid,const char *why) {if(!valid)throw std::runtime_error(why);}
inline std::uint64_t signed32(unsigned value) {return std::uint64_t(std::int64_t(std::int32_t(value)));}
inline unsigned half(unsigned address) {return unsigned(std::int32_t(std::int16_t(ld16(address))));}
inline screen_source::Draw make(unsigned index,unsigned flags) {
    require(source_witness::matches(source_witness::Proof::ui_leaf),"Native UI leaf source changed");
    screen_source::Draw draw;draw.textured=true;draw.blend=true;draw.count=2;
    screen_source::bind_texture(draw,index);
    sprite_palette_source::bind(draw.texture,flags);
    draw.frame=::at1::hud_source::source_frame();return draw;
}
inline void publish(Cpu &c,const screen_source::Draw &draw) {
    const auto consume=screen_source::submit.load(std::memory_order_acquire);
    require(consume && consume(c,draw),"Native UI leaf publication failed");
}
inline void clipped(Cpu &c) {
    const auto source=c.r[18].w[0];require(source<=kRamSize-20,"Native clipped sprite exceeds RAM");
    auto draw=make(c.r[17].w[0],ld16(source+14));const auto color=ld64(0xa7a778),z=signed32(ld32(0xa7a798));
    const auto u=(half(source+2)<<4)+8,v=(half(source+4)<<4)+8;
    for(unsigned i=0;i<2;++i){
        const auto x=i?signed32(c.r[22].w[0]+c.r[20].w[0]):c.r[22].d[0];
        const auto y=i?signed32(c.r[23].w[0]+c.r[21].w[0]):c.r[23].d[0];
        const auto position=x|(y<<16)|(z<<32);
        const auto uv=signed32(u+(i?c.r[20].w[0]:0))|(signed32(v+(i?c.r[21].w[0]:0))<<16);
        auto &out=draw.vertices[i];out.x=position&65535u;out.y=position>>16&65535u;out.z=position>>32;
        out.u=uv&16383u;out.v=uv>>16&16383u;out.rgba=unsigned(color);out.q=std::bit_cast<float>(unsigned(color>>32));
    }
    publish(c,draw);
}
inline void fog_quad(Cpu &c,bool stretched) {
    const auto source=c.r[stretched?17:16].w[0],frame=c.r[29].w[0];
    require(source<=kRamSize-20 && frame<=kRamSize-112,"Native fog sprite exceeds RAM");
    auto draw=make(c.r[18].w[0],ld16(source+14));draw.count=4;draw.topology=scene_source::WorldTopology::strip;draw.fog=true;
    const auto x=c.r[stretched?20:22].w[0],y=c.r[stretched?21:23].w[0];
    const auto width=c.r[stretched?22:19].w[0],height=stretched?ld32(frame+96):c.r[20].w[0];
    const auto z=c.r[stretched?23:30].w[0]&0xffffffu;
    const auto fog=stretched?c.r[30].w[0]:ld32(frame+16);
    const auto rgba=mesh::read_rgba8(0xc265d0,ld32);
    for(unsigned i=0;i<4;++i){auto &out=draw.vertices[i];
        out.x=(x+((i&1)?width:0))&65535u;out.y=(y+((i&2)?height:0))&65535u;out.z=z;
        out.u=(half(source+((i&1)?6:2))<<4)&16383u;
        out.v=(half(source+((i&2)?8:4))<<4)&16383u;
        out.rgba=rgba;out.fog=fog&255u;
    }
    // Both source templates use XYZF2. Their common fourth lane carries
    // the same suppression bit for all four vertices in this source draw.
    draw.material_only=(fog&0x800u)!=0;
    publish(c,draw);
}
} // namespace ps2::at1_ui_leaf_source
