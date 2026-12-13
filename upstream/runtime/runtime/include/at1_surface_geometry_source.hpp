#pragma once

#include "at1_primitive_source.hpp"
#include "at1_surface_source.hpp"
#include "at1_capture_source.hpp"

namespace ps2::at1_surface_geometry_source {
namespace detail {
using at1_primitive_source::detail::require;
using at1_primitive_source::detail::span;
using at1_primitive_source::detail::color;
using at1_primitive_source::detail::vertex;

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
    const auto rgba=color(record);std::array<bool,4> emit{};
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
    else result.texture=at1_font_source::detail::texture(unsigned(index));
    const auto rgba=ld32(0xa7a778);const auto q=std::bit_cast<float>(ld32(0xa7a77c));
    for(unsigned i=0;i<4;++i) {
        const auto p=record+6+10*i;
        const auto uv=std::uint64_t(std::int64_t(std::int16_t(ld16(p))))|
            (std::uint64_t(std::int64_t(std::int16_t(ld16(p+2))))<<16);
        auto &v=result.vertices[i];
        v=vertex(ld16(p+4),ld16(p+6),ld16(p+8),rgba,unsigned(uv),unsigned(uv>>16));v.q=q;
    }
    at1_primitive_source::detail::publish(c,result);c.budget-=113;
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
