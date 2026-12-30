#pragma once
#include "ps2/vertex_channels.hpp"

#include "at1_primitive_source.hpp"
#include "at1_surface_source.hpp"
#include "at1_capture_source.hpp"
#include "at1_camera_projection.hpp"
#include "at1_sprite_palette_source.hpp"
#include <cmath>

namespace ps2::at1_surface_geometry_source {
namespace detail {
using at1_primitive_source::detail::require;
using at1_primitive_source::detail::span;
using at1_primitive_source::detail::vertex;

// 183670 copies the previous display, then blends a rotating capture over it.
// Outside the shrinking capture that leaves a frozen rectangle. Reconstruct
// only the missing margins by reflecting UVs at the capture's local edges.
// Keep the original two triangles, angle, tint, depth and blend at the center.
inline bool vortex(Cpu &c,const screen_source::Draw &draw) {
    const auto &v=draw.vertices;
    const auto scale=::at1::camera::active_x_scale();
    if(!(scale>0.f && scale<=1.f) || v[0].u>=v[1].u || v[0].v>=v[2].v ||
       v[0].u!=v[2].u || v[1].u!=v[3].u || v[0].v!=v[1].v || v[2].v!=v[3].v)return false;
    // Project the centered display aperture onto each local axis in 12.4.
    // Allow a pixel of rounding at the boundary of the rotated source.
    const auto half_w=std::min(32768.,320.*16/scale+16),half_h=224.*16+16;
    struct Extension { int x,y,uv; };
    const auto extend=[&](unsigned i,unsigned uv) {
        const double x=int(v[i].x)-int(v[0].x),y=int(v[i].y)-int(v[0].y);
        const auto square=x*x+y*y;
        if(!square)return Extension{};
        const auto extra=(half_w*std::abs(x)+half_h*std::abs(y))/square-.5;
        if(extra<=0)return Extension{};
        return Extension{int(std::round(x*extra)),int(std::round(y*extra)),
                         int(std::round(uv*std::min(extra,1.)))};
    };
    const auto u=extend(1,v[1].u-v[0].u),t=extend(2,v[2].v-v[0].v);
    if(!u.uv && !t.uv)return false;

    // One ordered publication and surface lease for the entire grid.
    screen_source::TriangleRun run;
    run.topology=screen_source::TriangleRun::Topology::indexed;
    run.draw=draw;run.draw.topology=scene_source::WorldTopology::triangles;
    run.draw.count=3;run.draw.frame=::at1::hud_source::source_frame();
    const int cols=u.uv?4:2,rows=t.uv?4:2;
    run.vertices.reserve(cols*rows);
    run.indices.reserve(2*(cols-1)*(rows-1));
    for(int y=0;y<rows;++y)for(int x=0;x<cols;++x) {
        const int a=x-(cols==4),b=y-(rows==4);
        const int col=std::clamp(a,0,1),row=std::clamp(b,0,1);
        const int dx=a-col,dy=b-row;
        auto out=v[2*row+col];
        out.x=std::clamp(int(out.x)+u.x*dx+t.x*dy,0,65535);
        out.y=std::clamp(int(out.y)+u.y*dx+t.y*dy,0,65535);
        out.u-=u.uv*dx;out.v-=t.uv*dy;
        run.vertices.push_back(out);
    }
    using Index=std::uint8_t;
    for(int y=0;y<rows-1;++y)for(int x=0;x<cols-1;++x) {
        const int i=y*cols+x;
        const auto &p=run.vertices[i],&q=run.vertices[i+1],&r=run.vertices[i+cols],&s=run.vertices[i+cols+1];
        if(std::max({p.x,q.x,r.x,s.x})<32768-half_w || std::min({p.x,q.x,r.x,s.x})>32768+half_w ||
           std::max({p.y,q.y,r.y,s.y})<32768-half_h || std::min({p.y,q.y,r.y,s.y})>32768+half_h)continue;
        run.indices.push_back({Index(i),Index(i+1),Index(i+cols)});
        run.indices.push_back({Index(i+1),Index(i+cols),Index(i+cols+1)});
    }
    const auto submit=screen_source::submit_run.load(std::memory_order_acquire);
    require(submit && submit(c,std::move(run)),"Native vortex publication failed");
    return true;
}

}

// The 1119F0 and 111F58 callers have finished their own corner and projector
// math. Their input record is source data; no output envelope is constructed.
inline void draw(Cpu &c,bool strip) {
    using namespace detail;
    require(source_witness::matches(strip ? source_witness::Proof::surface_strip : source_witness::Proof::surface_rectangle),
            "Native surface geometry source changed");
    const auto record=c.r[5].w[0];
    require(!(record&15u) && span(record,strip?144:80),"Native surface vertices exceed RAM");
    screen_source::Draw result;result.effect_alternative=at1_effect_graph_cut::surface_alternative(c);
    result.count=strip?4:2;
    result.topology=strip?scene_source::WorldTopology::strip:scene_source::WorldTopology::rectangle;
    result.textured=true;result.blend=true;result.fixed_uv=true;
    at1_surface_source::texture(result,c.r[6].d[0]);
    const auto rgba=mesh::read_rgba8(record,ld32);std::array<bool,4> emit{};
    for(unsigned i=0;i<result.count;++i) {
        const auto uv=record+16+(strip?16:32)*i;
        const auto position=strip?record+80+16*i:uv+16;
        result.vertices[i]=vertex(ld32(position),ld32(position+4),ld32(position+8),rgba,ld32(uv),ld32(uv+4));
        emit[i]=!(ld32(position+12)&0x8000u);
    }
    (void)at1_primitive_source::detail::publish_projected(c,result,emit);
    c.budget-=strip?84:64;c.pc=c.r[31].w[0];
}

// 1122A8 is the indexed four-corner compositor. Captured slot 4 is owned
// by 182CB8/183670; normal images retain their real resource callbacks.
inline void indexed_quad(Cpu &c,unsigned record,bool captured) {
    using namespace detail;
    require(source_witness::matches(source_witness::Proof::surface_fan),"Native surface geometry source changed");
    require(span(record,46),"Native indexed surface vertices exceed RAM");
    const auto index=std::int16_t(ld16(record+4));
    require(index>=0 && (index==4)==captured,"Native indexed surface owner changed");
    screen_source::Draw result;result.count=4;result.topology=scene_source::WorldTopology::strip;
    result.textured=true;result.blend=true;result.fixed_uv=true;
    if(captured)at1_capture_source::texture(result);
    else {
        result.texture=at1_font_source::detail::texture(unsigned(index));
        // 115CBC first applies its palette bias to the sprite in s1, then
        // passes its own stack record to 1122A8. At this continuation the
        // stack (not the live r17) owns both the sprite and saved return.
        const auto sp=c.r[29].w[0];
        if(result.texture.palette && record==sp+32 && ld64(sp+16)==0x115ff0 &&
           ld32(0x115fe8)==0x0c0448aau && ld32(0x115fec)==0x03a0282du &&
           ld32(0x115ff0)==0x962f000eu) {
            const auto sprite=ram_address::offset(ld32(sp+8));
            if(span(sprite,20) && ld16(sprite)==index)
                sprite_palette_source::bind(result.texture,ld16(sprite+14));
        }
    }
    const auto rgba=ld32(0xa7a778);const auto q=std::bit_cast<float>(ld32(0xa7a77c));
    for(unsigned i=0;i<4;++i) {
        const auto p=record+6+10*i;
        const auto uv=std::uint64_t(std::int64_t(std::int16_t(ld16(p))))|
            (std::uint64_t(std::int64_t(std::int16_t(ld16(p+2))))<<16);
        auto &v=result.vertices[i];
        v=vertex(ld16(p+4),ld16(p+6),ld16(p+8),rgba,unsigned(uv),unsigned(uv>>16));v.q=q;
    }
    const auto effect=c.r[18].w[0];
    const bool extended=captured && c.r[31].w[0]==0x183798 && record==c.r[29].w[0]+96 &&
       span(effect,36) && ld8(effect+34) && ld8(effect+35)==7 &&
       ld32(0x183790)==0x0c0448aau && ld32(0x183794)==0x0220282du && vortex(c,result);
    if(!extended)at1_primitive_source::detail::publish(c,result);
    c.budget-=113;
}
inline bool captured_indexed_quad(Cpu &c) {
    if(std::int16_t(ld16(c.r[5].w[0]+4))!=4)return false;
    indexed_quad(c,c.r[5].w[0],true);c.pc=c.r[31].w[0];return true;
}
inline void finish_indexed_quad(Cpu &c) {
    indexed_quad(c,c.r[17].w[0],false);
    c.r[16].d[0]=ld64(c.r[29].w[0]);c.r[17].d[0]=ld64(c.r[29].w[0]+8);
    c.r[31].d[0]=ld64(c.r[29].w[0]+16);
    c.r[29].sd[0]=std::int32_t(c.r[29].w[0]+32);c.pc=c.r[31].w[0];
}
} // namespace ps2::at1_surface_geometry_source
