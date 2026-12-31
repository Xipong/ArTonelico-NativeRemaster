#pragma once
#include "ps2/vertex_channels.hpp"
#include "at1_actor_projection.hpp"
#include "at1_effect_graph_cut.hpp"

#include "ps2/cpu.hpp"
#include "ps2/memory.hpp"
#include "at1_battle_pointer.hpp"
#include "at1_font_source.hpp"
#include "at1_texture_labels.hpp"
#include "ps2/generated.hpp"
#include <algorithm>
#include <bit>
#include <cstring>

namespace ps2::at1_primitive_source {
namespace detail {
using at1_font_source::detail::require;
using at1_font_source::detail::span;
using at1_font_source::detail::texture;
using at1_font_source::detail::vertex;
using Values=scene_source::WorldMaterialValues;
inline screen_source::Vertex small_position(int x,int y,int z,unsigned rgba) {
    const auto value=(std::uint64_t(std::int64_t(x)+1728)<<4)|
        (std::uint64_t(std::int64_t(y)+1824)<<20)|(std::uint64_t(std::int64_t(z))<<32);
    return vertex(unsigned(value),unsigned(value>>16),unsigned(value>>32),rgba);
}
inline void publish(Cpu &c,screen_source::Draw &draw) {
    draw.material.second_context=draw.context!=0;
    draw.frame=::at1::hud_source::source_frame();
    const auto consume=screen_source::submit.load(std::memory_order_acquire);
    require(consume && consume(c,draw),"Native primitive publication failed");
}
// The source's fourth position lane can suppress a completed primitive.
// Keep that decision at the author: every accepted native draw is complete.
inline bool publish_projected(Cpu &c,screen_source::Draw &draw,const std::array<bool,4> &emit) {
    if(draw.count==2) {
        draw.material_only=!emit[1];publish(c,draw);return emit[1];
    }
    if(emit[2] && emit[3]) {publish(c,draw);return true;}
    bool any=false;
    for(unsigned i=2;i<4;++i)if(emit[i]) {
        auto triangle=draw;triangle.count=3;
        triangle.vertices[0]=draw.vertices[i-2];triangle.vertices[1]=draw.vertices[i-1];
        triangle.vertices[2]=draw.vertices[i];publish(c,triangle);any=true;
    }
    if(!any) {draw.material_only=true;publish(c,draw);}
    return false;
}
// Hover changes only the visible tint. Hit evidence still comes exclusively
// from completed publications, with unchanged geometry, opacity and depth.
inline void publish_icon(Cpu &c,unsigned stack,unsigned primitive,screen_source::Draw &draw,
                         const std::array<bool,4> &emit) {
    if(emit[2] && emit[3] && at1_battle_pointer::highlight_icon &&
       at1_battle_pointer::highlight_icon(stack,primitive)) {
        for(auto &vertex:draw.vertices) {
            const auto rgb=vertex.rgba;
            const auto red=std::min(255u,(rgb&255u)+48);
            const auto green=std::min(255u,((rgb>>8)&255u)+32);
            const auto blue=((rgb>>16)&255u)*3/4;
            vertex.rgba=(rgb&0xff000000u)|(blue<<16)|(green<<8)|red;
        }
    }
    if(!publish_projected(c,draw,emit))return;
    at1_battle_pointer::PrimitiveDraw source;
    source.stack=stack;source.primitive=primitive;
    for(unsigned i=0;i<4;++i)source.vertices[i]={draw.vertices[i].x,draw.vertices[i].y};
    at1_battle_pointer::observe_primitive_draw(source);
}
}

// Each empty bucket is {next, type=0}. The original loop still executes
// the final iteration, the terminator and any backedge that can yield.
inline void link_empty_buckets(Cpu &c) {
    const auto index=c.r[13].sd[0],limit=c.r[12].sd[0];
    if(c.budget<8 || index<0 || index>=limit || limit>0x7fffffff ||
       c.r[15].w[0]!=unsigned(index)*8)return;
    const auto count=std::min(unsigned(c.budget)/8,unsigned(limit-index-1));
    const auto at=c.r[4].w[0]+c.r[15].w[0];
    if(!count || at>=kRamSize || count>(kRamSize-at)/8 ||
       !ram_policy::group_ram_writes(at,count*8))return;
    auto *out=ram_access_range(at,count*8);
    for(unsigned i=0;i<count;++i) {
        const std::uint32_t bucket[]{at+(i+1)*8,0};
        std::memcpy(out+i*8,bucket,sizeof bucket);
    }
    set32(c.r[13],unsigned(index)+count);
    set32(c.r[14],at+count*8);
    set32(c.r[15],(unsigned(index)+count)*8);
    c.budget-=int(count*8);
}

// A zero tag dispatches through a writable guest table. Only fold a run
// while the live target is the empty handler and the links are sequential.
inline void visit_empty_buckets(Cpu &c) {
    constexpr unsigned table=0x9858c0, empty=0x12f918, clocks=2+4+7+2;
    const auto at=c.r[16].w[0];
    if(!at || c.budget<int(clocks))return;
    const auto slots=ram_uncontended_span(at,unsigned(c.budget)/clocks*8);
    unsigned bytes=0;
    while(bytes+8<=slots.size()) {
        std::uint32_t bucket[2];
        std::memcpy(bucket,slots.data()+bytes,sizeof bucket);
        if(bucket[1] || bucket[0]!=at+bytes+8)break;
        bytes+=8;
    }
    if(!bytes)return;
    const auto target=ram_uncontended_span(table,4);
    if(target.size()!=4 || load<std::uint32_t>(target.data())!=empty)return;
    set32(c.r[14],table);
    set32(c.r[15],empty);
    set32(c.r[16],at+bytes);
    c.pc=empty;
    c.budget-=int(bytes/8*clocks);
}

// 10F0E8 authors the four independent edges of a rectangle. Its eight
// endpoints are preserved as two native line groups, in the original order.
inline void border(Cpu &c) {
    using namespace detail;
    require(source_witness::matches(source_witness::Proof::ui_border),"Native primitive source changed");
    const auto source=c.r[5].w[0];require(span(source,14),"Native border source exceeds RAM");
    const auto rgba=ld32(source);const auto z=std::int16_t(ld16(source+8));
    const auto x0=std::int16_t(ld16(source+4)),y0=std::int16_t(ld16(source+6));
    const auto x1=std::int16_t(ld16(source+10)),y1=std::int16_t(ld16(source+12));
    const std::array corners{small_position(x0,y0,z,rgba),small_position(x1,y0,z,rgba),
        small_position(x1,y1,z,rgba),small_position(x0,y1,z,rgba)};
    screen_source::Draw draw;draw.topology=scene_source::WorldTopology::lines;
    draw.fixed_uv=false;draw.blend=true;draw.count=4;
    for(unsigned i=0;i<4;i+=2) {
        draw.vertices={corners[i],corners[(i+1)&3],corners[(i+1)&3],corners[(i+2)&3]};
        publish(c,draw);
    }
    c.budget-=161;c.pc=c.r[31].w[0];
}

inline void strip(Cpu &c) {
    using namespace detail;
    require(source_witness::matches(source_witness::Proof::ui_strip),"Native primitive source changed");
    const auto source=c.r[5].w[0];require(span(source,28),"Native strip source exceeds RAM");
    screen_source::Draw draw;draw.topology=scene_source::WorldTopology::strip;
    draw.fixed_uv=false;draw.blend=true;draw.count=4;const auto rgba=ld32(source);
    for(unsigned i=0;i<4;++i)draw.vertices[i]=small_position(
        std::int16_t(ld16(source+4+6*i)),std::int16_t(ld16(source+6+6*i)),
        std::int16_t(ld16(source+8+6*i)),rgba);
    publish(c,draw);c.budget-=108;c.pc=c.r[31].w[0];
}

// 1120B8 enters here after all original image/palette callbacks. The source
// record already contains projected positions; preserve its VU STQ scaling.
inline void stq(Cpu &c) {
    using namespace detail;
    require(source_witness::matches(source_witness::Proof::ui_stq),"Native primitive source changed");
    const auto record=c.r[17].w[0];require(span(record,152),"Native STQ source exceeds RAM");
    screen_source::Draw draw;draw.topology=scene_source::WorldTopology::strip;
    draw.fixed_uv=false;draw.textured=true;draw.blend=true;draw.count=4;
    draw.texture=texture(ld32(record+144));const auto rgba=mesh::read_rgba8(record,ld32);
    std::array<bool,4> emit{};
    for(unsigned i=0;i<4;++i) {
        const auto position=record+80+16*i;
        c.f[0]=fp::cvt_s_w(ld32(position+12));set32(c.r[8],c.f[0]);
        ld128(record+16+16*i,c.vu0.vf[4]);c.vu0.vf[5]=c.r[8];
        vu::div(c.vu0,c.vu0.vf[0].w[3],c.vu0.vf[5].w[0]);
        vu::mulbc4<1>(c.vu0,14u,4u,4u,c.vu0.q);
        auto &v=draw.vertices[i];v=vertex(ld32(position),ld32(position+4),ld32(position+8),rgba);
        v.s=c.vu0.vf[4].f[0];v.t=c.vu0.vf[4].f[1];v.q=c.vu0.vf[4].f[2];
        emit[i]=!(ld32(position+12)&0x8000u);
    }
    if(emit[2] && emit[3] && ld32(c.r[29].w[0]+32)==0x12d134)
        publish_icon(c,c.r[29].w[0]+48,record-64,draw,emit);
    else publish_projected(c,draw,emit);
    c.budget-=134;
}

// 12CD90 keeps its projection, clipping and material callbacks. Its fog
// curve is evaluated from the authored projected W, never from output RAM.
inline void fog_strip(Cpu &c) {
    using namespace detail;at1_glyph_cache::require_source(at1_glyph_cache::Author::record);
    const auto record=c.r[16].w[0],parameters=c.r[20].w[0],stack=c.r[29].w[0];
    require(span(record,228) && span(parameters,76) && span(stack,80),"Native fog strip exceeds RAM");
    screen_source::Draw draw;draw.topology=scene_source::WorldTopology::strip;
    draw.smooth=true;draw.fixed_uv=false;draw.textured=true;draw.fog=true;draw.blend=true;draw.count=4;
    const auto image=ld32(record+208);
    draw.texture=texture(image);const auto rgba=mesh::read_rgba8(record+64,ld32);
    std::array<bool,4> emit{};
    for(unsigned i=0;i<4;++i) {
        c.f[0]=ld32(stack+4*i);set32(c.r[8],c.f[0]);c.vu0.vf[5]=c.r[8];
        ld128(record+80+16*i,c.vu0.vf[4]);vu::mulbc4<1>(c.vu0,14u,4u,4u,c.vu0.vf[5].w[0]);
        const auto position=record+144+16*i,depth=ld32(position+12);
        const auto w=fp::cvt_s_w(depth);unsigned fog;
        fpu_compare(c,fp::key(w)<=fp::key(ld32(parameters+32)));
        if(c.fcr31&kFpuCondition)fog=fp::cvt_w_s(ld32(parameters+40));
        else {
            fpu_compare(c,fp::key(ld32(parameters+36))<=fp::key(w));
            if(c.fcr31&kFpuCondition)fog=fp::cvt_w_s(ld32(parameters+44));
            else {
                mmi::mult(c,0,depth-ld32(parameters+64),ld32(parameters+56));
                const auto divisor=ld32(parameters+60);mmi::div(c,0,c.lo.w[0],divisor);
                if(!divisor)breakpoint(c,0x12d080);
                fog=c.lo.w[0]+ld32(parameters+72);
            }
        }
        auto &v=draw.vertices[i];v=vertex(ld32(position),ld32(position+4),(ld32(position+8)>>4)&0xffffffu,rgba);
        v.s=c.vu0.vf[4].f[0];v.t=c.vu0.vf[4].f[1];v.q=c.vu0.vf[4].f[2];v.fog=std::uint8_t(fog);
        emit[i]=!(fog&0x800u);
    }
    if (image==18 && (emit[2] || emit[3]) && at1_texture_labels::projected_save_caption &&
        at1_texture_labels::startup_binding)
        at1_texture_labels::projected_save_caption(c,*at1_texture_labels::startup_binding,draw);
    publish_icon(c,stack,record,draw,emit);
    c.budget-=208;
}

enum class HseShape { rectangle,strip,rotated_strip };
inline void projected_hse(Cpu &c,HseShape shape) {
    using namespace detail;
    require(source_witness::matches(source_witness::Proof::actor),"Native primitive source changed");
    const auto stack=c.r[29].w[0],sprite=c.r[20].w[0];
    const auto *part=at1_actor_projection::current_source(c);
    require(span(stack,352) && span(sprite,160) && part,"Native projected sprite lacks a source part");
    const auto flags=part->flags;const auto source_flags=ld32(sprite+148);
    const bool rotated=shape==HseShape::rotated_strip;
    const bool flip_x=bool(flags&1)!=(!rotated && bool(source_flags&2));
    const bool flip_y=bool(flags&2)!=(!rotated && bool(source_flags&4));
    const auto u=unsigned(part->u),v=unsigned(part->v);
    const auto width=part->width,height=part->height;
    const auto u0=(u+(flip_x?width+255:0))*16,u1=(u+(flip_x?256:width))*16;
    const auto v0=(v+(flip_y?height+255:0))*16,v1=(v+(flip_y?256:height))*16;
    const auto alpha=::at1::hse_source::part_alpha(ld8(sprite+119),flags);
    const auto rgba=(ld32(sprite+116)&0xffffffu)|(unsigned(alpha)<<24);
    const bool rectangle=shape==HseShape::rectangle;
    screen_source::Draw draw;draw.effect_alternative=at1_effect_graph_cut::hse_alternative(c,true);
    draw.topology=rectangle?scene_source::WorldTopology::rectangle:scene_source::WorldTopology::strip;
    draw.textured=true;draw.blend=true;draw.count=rectangle?2:4;draw.texture=texture(c.r[21].w[0]);
    const auto *projected=at1_actor_projection::current(c);
    require(projected && projected->count==draw.count,"Native HSE part lacks a complete projection");
    const auto override_depth=ld32(stack+192);std::array<bool,4> emit{};
    for(unsigned i=0;i<draw.count;++i) {
        const auto corner=rectangle && i?3u:i;
        const auto &point=projected->corners[i];
        draw.vertices[i]=vertex(point.x16,point.y16,override_depth?override_depth:point.depth,rgba,
            corner&1?u1:u0,corner&2?v1:v0);emit[i]=!point.masked;
    }
    const bool complete=publish_projected(c,draw,emit);
    const unsigned triangles=rectangle ? (complete ? 3u : 0u) : unsigned(emit[2])|(unsigned(emit[3])<<1);
    if(triangles)at1_battle_pointer::observe_body_draw({stack,sprite,part->offset,draw.count,triangles,projected->pick_points(),alpha});
    set32(c.r[14],at1_actor_projection::ordinal(c));c.budget-=rectangle?78:94;
}
} // namespace ps2::at1_primitive_source
