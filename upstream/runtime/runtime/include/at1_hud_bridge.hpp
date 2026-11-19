#pragma once
// Exact GS draw-state adaptation for authenticated HUD endpoints. This gate
// never infers HUD ownership from position, texture identity or sprite type.
#include "at1_hud_packets.hpp"
#include <algorithm>
#include <cmath>

namespace at1::hud_bridge {
struct Draw {
    ui_coordinates::CanvasSpace space;
    ui_coordinates::RectD source_clip,uv;
    std::uint32_t rgba{};
    unsigned tfx{};
    bool textured{},tcc{};
};
template<class State,class Vertex>
bool admit(const State &state,const Vertex *vertices,int count,const hud_packets::Pair &pair,Draw &out) {
    if(count!=2 || !vertices || !hud_packets::current(pair) || !hud_packets::same_owner(pair.first,pair.second) ||
       !ui_coordinates::valid(pair.first.display))return false;
    // These pinned producers write PRIM themselves. FST sprites and flat,
    // source-over bars are the only supported operations; no fog, AA or IIP.
    const auto attr=state.prim&0x7ffu;
    if(!(state.prmodecont&1u) || (attr!=0x156u && attr!=0x46u) || state.scanmsk || state.pabe ||
       !(state.colclamp&1u))return false;
    const auto &c=state.ctx[0];
    if((c.alpha&255u)!=0x44u || c.fba || (c.test&0x4000u) ||
       ((c.test&1u)&&((c.test>>1)&7u)!=1u) || !(c.zbuf&(1ull<<32)) ||
       ((c.test&(1u<<16))&&((c.test>>17)&3u)!=1u) || (c.frame>>32))return false;
    const unsigned psm=unsigned(c.frame>>24)&63u,bw=unsigned(c.frame>>16)&63u;
    if(psm>1 || !bw || (c.xyoffset&65535u)!=1728*16 || ((c.xyoffset>>32)&65535u)!=1824*16)return false;
    const auto xyz=[](const Vertex &v){return std::uint64_t(v.x)|(std::uint64_t(v.y)<<16)|(std::uint64_t(v.z)<<32);};
    if(vertices[0].x>65535 || vertices[0].y>65535 || vertices[1].x>65535 || vertices[1].y>65535 ||
       xyz(vertices[0])!=pair.first.actual || xyz(vertices[1])!=pair.second.actual ||
       vertices[0].z!=vertices[1].z)return false;
    const auto point=[](std::uint64_t p){return ui_coordinates::Point{
        (int(p&65535u)-1728*16)/16.0,(int((p>>16)&65535u)-1824*16)/16.0};};
    const auto a=point(pair.first.actual),b=point(pair.second.actual);
    const auto original_a=point(pair.first.original),original_b=point(pair.second.original);
    if(a.x==b.x || a.y==b.y || original_a.x==original_b.x || original_a.y==original_b.y ||
       std::min(a.x,b.x)<0 || std::max(a.x,b.x)>640 || std::min(a.y,b.y)<0 || std::max(a.y,b.y)>448 ||
       std::min(original_a.x,original_b.x)<0 || std::max(original_a.x,original_b.x)>640 ||
       std::min(original_a.y,original_b.y)<0 || std::max(original_a.y,original_b.y)>448)return false;
    const unsigned left=unsigned(c.scissor)&2047u,right=unsigned(c.scissor>>16)&2047u;
    const unsigned top=unsigned(c.scissor>>32)&2047u,bottom=unsigned(c.scissor>>48)&2047u;
    if(left>right || top>bottom || std::max(a.x,b.x)>bw*64.0)return false;
    // Source pages must be linear and nonwrapping, even though the new HUD
    // itself no longer writes them. Unknown framebuffer layouts stay original.
    const auto last_page=std::uint64_t(std::ceil(std::max(a.y,b.y))-1)/32*bw+
        std::uint64_t(std::ceil(std::max(a.x,b.x))-1)/64;
    if((c.frame&511u)*8192+(last_page+1)*8192>(4u<<20))return false;
    const auto unmap=[](double x,double a0,double a1,double b0,double b1){return b0+(x-a0)*(b1-b0)/(a1-a0);};
    const auto x0=unmap(left,a.x,b.x,original_a.x,original_b.x);
    const auto x1=unmap(right+1.0,a.x,b.x,original_a.x,original_b.x);
    const auto y0=unmap(top,a.y,b.y,original_a.y,original_b.y);
    const auto y1=unmap(bottom+1.0,a.y,b.y,original_a.y,original_b.y);
    Draw next;
    next.space=ui_coordinates::make_canvas(pair.first.display);
    next.source_clip={std::min(x0,x1),std::min(y0,y1),std::max(x0,x1),std::max(y0,y1)};
    next.textured=attr==0x156u;next.tcc=bool((c.tex0>>34)&1u);next.tfx=unsigned(c.tex0>>35)&3u;
    // The current native image sampler preserves the authored nearest taps.
    // Linear and mip filters need their own explicit window sampling adapter.
    if(next.textured && (next.tfx>1 || (c.tex1&0x1e0u) || vertices[0].u>0x3fff || vertices[0].v>0x3fff ||
       vertices[1].u>0x3fff || vertices[1].v>0x3fff))return false;
    next.uv={vertices[0].u/16.0,vertices[0].v/16.0,vertices[1].u/16.0,vertices[1].v/16.0};
    const auto &color=vertices[1];
    if(color.a>128)return false;
    next.rgba=unsigned(color.r)|(unsigned(color.g)<<8)|(unsigned(color.b)<<16)|(unsigned(color.a)<<24);
    out=next;return true;
}
} // namespace at1::hud_bridge
