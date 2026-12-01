#pragma once
#include "at1_capture_source.hpp"
#include "at1_projected_source.hpp"
#include "at1_screen_source.hpp"
#include "ps2/generated.hpp"
#include "source_memory_revision.hpp"
#include <bit>
#include <stdexcept>

namespace ps2::mesh_source {
// Geometry lives in the source grid, projected polygon arrays or sorted
// triangle list. Native publication never allocates or reads graphics output.
struct Witness {unsigned first,last,hash;};
inline constexpr Witness witnesses[]{
    {0x181418,0x18213c,0x8b14289e},
    {0x1cc874,0x1ccfd0,0xf7c9e630},
    {0x1df3ac,0x1dfa10,0x2ec97153},
    {0xa78c40,0xa78c60,0x4382406e},
    {0xa23d80,0xa23d88,0x94742dc9},
};
static_assert([] {
    constexpr auto proof=source_memory_revision::Proof::effect_mesh;
    for(const auto &w:witnesses)
        if(!(w.first<0x800000 ? source_memory_revision::covers_code(proof,w.first,w.last-w.first) :
                               source_memory_revision::covers_data(proof,w.first,w.last-w.first)))return false;
    return true;
}());
inline void authenticate() {
    static source_memory_revision::CachedCheck check;
    if(!check.matches(source_memory_revision::revision(PS2_RAM,source_memory_revision::Proof::effect_mesh),[]{
        for(const auto &w:witnesses) {
            unsigned hash=2166136261u;
            for(unsigned at=w.first;at<w.last;++at)hash=(hash^PS2_RAM[at])*16777619u;
            if(hash!=w.hash)return false;
        }
        return true;
    }))throw std::runtime_error("Effect mesh source changed");
}
[[noreturn]] inline void retired() {throw std::runtime_error("Retired effect mesh continuation");}
inline unsigned address(unsigned at,unsigned bytes) {
    at=ram_address::offset(at);
    if(!at || bytes>kRamSize || at>kRamSize-bytes)
        throw std::runtime_error("Invalid effect mesh source range");
    return at;
}
inline unsigned rgba(const Reg128 &color) {
    unsigned result{};
    for(unsigned i=0;i<4;++i)result|=(color.w[i]&255)<<(8*i);
    return result;
}
inline screen_source::Vertex projective(const Reg128 &stq,const Reg128 &color,const Reg128 &position) {
    screen_source::Vertex out;out.x=position.w[0]&65535;out.y=position.w[1]&65535;
    out.z=position.w[2]&0xffffff;out.fog=position.w[3]>>4&255;out.rgba=rgba(color);
    out.s=std::bit_cast<float>(stq.w[0]);out.t=std::bit_cast<float>(stq.w[1]);out.q=std::bit_cast<float>(stq.w[2]);
    return out;
}
inline void texture(screen_source::Draw &draw,unsigned index) {
    if(index==4)at1_capture_source::texture(draw);
    else projected_source::descriptor_texture(draw,index);
}
inline screen_source::Draw textured(scene_source::WorldTopology topology,unsigned count,unsigned index) {
    screen_source::Draw draw;draw.topology=topology;draw.count=count;
    draw.textured=true;draw.smooth=true;draw.fog=true;draw.blend=true;draw.fixed_uv=false;
    texture(draw,index);return draw;
}
inline void publish(Cpu &c,screen_source::Draw &draw) {
    authenticate();draw.frame=::at1::hud_source::source_frame();
    const auto submit=screen_source::submit.load(std::memory_order_acquire);
    if(!submit || !submit(c,draw))throw std::runtime_error("Effect mesh draw was not accepted");
}
// Four fully typed vertices extend the polygon author's ordinary EE frame.
// This state survives source preemption and RAM save/restore automatically.
// The retained/sorted source-record branch keeps its existing records.
inline void store_vertex(unsigned at,const screen_source::Vertex &v) {
    at=address(at,40);
    st32(at,v.x);st32(at+4,v.y);st32(at+8,v.z);st32(at+12,v.rgba);
    st32(at+16,v.u);st32(at+20,v.v);st32(at+24,std::bit_cast<unsigned>(v.s));
    st32(at+28,std::bit_cast<unsigned>(v.t));st32(at+32,std::bit_cast<unsigned>(v.q));st32(at+36,v.fog);
}
inline screen_source::Vertex load_vertex(unsigned at) {
    at=address(at,40);screen_source::Vertex v;
    v.x=ld32(at);v.y=ld32(at+4);v.z=ld32(at+8);v.rgba=ld32(at+12);
    v.u=ld32(at+16);v.v=ld32(at+20);v.s=std::bit_cast<float>(ld32(at+24));
    v.t=std::bit_cast<float>(ld32(at+28));v.q=std::bit_cast<float>(ld32(at+32));v.fog=ld32(at+36);
    return v;
}
inline void polygon_vertex(Cpu &c) {
    if(c.r[11].w[0]>=4)throw std::runtime_error("Effect polygon exceeds source extent");
    store_vertex(c.r[29].w[0]+176+40*c.r[11].w[0],projective(c.vu0.vf[4],c.vu0.vf[6],c.vu0.vf[7]));
}
inline void polygon(Cpu &c) {
    const auto count=c.r[17].w[0];
    if(count!=3 && count!=4)throw std::runtime_error("Invalid effect polygon topology");
    auto draw=textured(count==3?scene_source::WorldTopology::triangles:scene_source::WorldTopology::fan,
                       count,ld32(c.r[29].w[0]+52));
    for(unsigned i=0;i<count;++i)draw.vertices[i]=load_vertex(c.r[29].w[0]+176+40*i);
    publish(c,draw);
}
inline void grid_material(Cpu &c,bool columns) {
    auto draw=textured(scene_source::WorldTopology::strip,0,columns?c.r[23].w[0]:c.r[22].w[0]);
    draw.material_only=true;publish(c,draw);
}
inline void grid_pair(Cpu &c,bool columns) {
    const auto pair=c.r[11].w[0];
    if(!pair)return;
    const auto width=c.r[20].w[0],line=c.r[17].w[0];
    const auto base=address(ld32(address(c.r[30].w[0]+152,4)),32);
    const auto index=columns?c.r[23].w[0]:c.r[22].w[0];
    auto draw=textured(scene_source::WorldTopology::triangles,3,index);
    Reg128 color;ld128(address(c.r[30].w[0]+48,16),color);
    std::array<screen_source::Vertex,4> points;
    std::array<bool,4> suppressed{};
    for(unsigned j=0;j<4;++j) {
        const auto across=pair-1+j/2,side=j&1;
        const std::uint64_t element=columns?std::uint64_t(across)*width+line+side:
                                               std::uint64_t(line+side)*width+across;
        if(element>(kRamSize-32-base)/32)throw std::runtime_error("Effect grid extent exceeds source RAM");
        const auto at=base+unsigned(element)*32;
        Reg128 position,stq;ld128(at,position);ld128(at+16,stq);
        points[j]=projective(stq,color,position);suppressed[j]=(position.w[3]&32768)!=0;
    }
    // Each completed source pair extends the same strip. These two triangles
    // preserve its alternating winding and the final/provoking source vertex.
    if(!suppressed[2]) {draw.vertices[0]=points[0];draw.vertices[1]=points[1];draw.vertices[2]=points[2];publish(c,draw);}
    if(!suppressed[3]) {draw.vertices[0]=points[2];draw.vertices[1]=points[1];draw.vertices[2]=points[3];publish(c,draw);}
}
inline void sorted_triangle(Cpu &c) {
    const auto node=address(c.r[17].w[0],12),number=ld32(node+8);
    if(number>=156)throw std::runtime_error("Invalid sorted effect triangle");
    const auto source=address(c.r[23].w[0]+number*6,6);
    screen_source::Draw draw;draw.topology=scene_source::WorldTopology::triangles;
    draw.count=3;draw.smooth=true;draw.blend=true;draw.fixed_uv=false;
    for(unsigned i=0;i<3;++i) {
        const auto index=std::int16_t(ld16(source+2*i));
        if(index<0 || index>=81)throw std::runtime_error("Invalid effect triangle point");
        const auto xy=address(c.r[19].w[0]+16*unsigned(index),16);
        Reg128 color;ld128(address(c.r[20].w[0]+16*unsigned(index),16),color);
        auto &v=draw.vertices[i];v.x=ld32(xy)&65535;v.y=ld32(xy+4)&65535;v.z=ld32(xy+8);v.rgba=rgba(color);
    }
    publish(c,draw);
}
} // namespace ps2::mesh_source
