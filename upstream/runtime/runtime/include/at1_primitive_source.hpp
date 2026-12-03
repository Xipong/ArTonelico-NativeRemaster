#pragma once
#include "at1_actor_projection.hpp"

#include "at1_art_trace.hpp"
#include "at1_battle_pointer.hpp"
#include "at1_font_source.hpp"
#include "at1_texture_labels.hpp"
#include "ps2/generated.hpp"
#include <bit>

namespace ps2::at1_primitive_source {
namespace detail {
using at1_font_source::detail::require;
using at1_font_source::detail::span;
using at1_font_source::detail::texture;
using at1_font_source::detail::vertex;
using Values=scene_source::WorldMaterialValues;
enum class Author : unsigned { border,strip,stq,projected_hse };
struct Source {unsigned address,bytes,hash;source_memory_revision::Proof proof;};
inline constexpr Source sources[]{
    {0x10f0e8,0x28c,0xa4827200,source_memory_revision::Proof::ui_border},
    {0x10f4f8,0x1ac,0xc0e8ce0d,source_memory_revision::Proof::ui_strip},
    {0x1120b8,0x1f0,0x287a96c7,source_memory_revision::Proof::ui_stq},
    {0x127a88,0xd50,0xdb51be96,source_memory_revision::Proof::actor},
};
static_assert([] {for(const auto &s:sources) {
    if(!source_memory_revision::covers_code(s.proof,s.address,s.bytes))return false;}
    return true;}());
inline void authenticate(Author author) {
    const auto index=unsigned(author);const auto source=sources[index];
    static std::array<source_memory_revision::CachedCheck,std::size(sources)> checks;
    require(checks[index].matches(source_memory_revision::revision(PS2_RAM,source.proof),[=] {
        unsigned hash=2166136261u;
        for(unsigned i=0;i<source.bytes;++i)hash=(hash^PS2_RAM[source.address+i])*16777619u;
        if(hash!=source.hash)return false;
        switch(author) {
        case Author::border:return ld64(0x94b400)==0xa400000000008001ull && ld64(0x94b408)==0x5555555510ull;
        case Author::strip:return ld64(0x94b420)==0x6400000000008001ull && ld64(0x94b428)==0x555510ull;
        case Author::stq:return ld64(0x94b580)==0xd02a400000008001ull && ld64(0x94b588)==0x5125125125126ull;
        case Author::projected_hse:return ld64(0xa76e28)==0x60ab400000008001ull &&
            ld64(0xa76e30)==0xa0aa400000008001ull && ld64(0xa76e38)==0xffffff5353535316ull;
        }
        return false;
    }),"Native primitive source changed");
}
inline unsigned color(unsigned address) {
    return (ld32(address)&255u)|((ld32(address+4)&255u)<<8)|
        ((ld32(address+8)&255u)<<16)|((ld32(address+12)&255u)<<24);
}
inline screen_source::Vertex small_position(int x,int y,int z,unsigned rgba) {
    const auto value=(std::uint64_t(std::int64_t(x)+1728)<<4)|
        (std::uint64_t(std::int64_t(y)+1824)<<20)|(std::uint64_t(std::int64_t(z))<<32);
    return vertex(unsigned(value),unsigned(value>>16),unsigned(value>>32),rgba);
}
inline void material(screen_source::Draw &draw,unsigned primitive,std::uint64_t rgbaq) {
    draw.material.fields=Values::primitive|Values::color;
    draw.material.primitive_value=primitive;draw.material.color_value=rgbaq;
    if(draw.textured) {
        const auto &last=draw.vertices[draw.count-1];
        if(draw.fixed_uv) {
            draw.material.fields|=Values::uv;
            draw.material.uv_value=last.u|(std::uint64_t(last.v)<<16);
        } else {
            draw.material.fields|=Values::st;
            draw.material.st_value=std::bit_cast<unsigned>(last.s)|
                (std::uint64_t(std::bit_cast<unsigned>(last.t))<<32);
        }
    }
}
inline void publish(Cpu &c,screen_source::Draw &draw) {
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
inline void pointer(unsigned stack,unsigned primitive,const screen_source::Draw &draw) {
    at1_battle_pointer::PrimitiveDraw source;
    source.stack=stack;source.primitive=primitive;
    for(unsigned i=0;i<4;++i)source.vertices[i]={draw.vertices[i].x,draw.vertices[i].y};
    at1_battle_pointer::observe_primitive_draw(source);
}
}

// 10F0E8 authors the four independent edges of a rectangle. Its eight
// endpoints are preserved as two native line groups, in the original order.
inline void border(Cpu &c) {
    using namespace detail;authenticate(Author::border);
    const auto source=c.r[5].w[0];require(span(source,14),"Native border source exceeds RAM");
    const auto rgba=ld32(source);const auto z=std::int16_t(ld16(source+8));
    const auto x0=std::int16_t(ld16(source+4)),y0=std::int16_t(ld16(source+6));
    const auto x1=std::int16_t(ld16(source+10)),y1=std::int16_t(ld16(source+12));
    const std::array corners{small_position(x0,y0,z,rgba),small_position(x1,y0,z,rgba),
        small_position(x1,y1,z,rgba),small_position(x0,y1,z,rgba)};
    screen_source::Draw draw;draw.topology=scene_source::WorldTopology::lines;
    draw.fixed_uv=false;draw.blend=true;draw.count=4;material(draw,0x41,rgba);
    for(unsigned i=0;i<4;i+=2) {
        draw.vertices={corners[i],corners[(i+1)&3],corners[(i+1)&3],corners[(i+2)&3]};
        publish(c,draw);
    }
    c.budget-=161;c.pc=c.r[31].w[0];
}

inline void strip(Cpu &c) {
    using namespace detail;authenticate(Author::strip);
    const auto source=c.r[5].w[0];require(span(source,28),"Native strip source exceeds RAM");
    screen_source::Draw draw;draw.topology=scene_source::WorldTopology::strip;
    draw.fixed_uv=false;draw.blend=true;draw.count=4;const auto rgba=ld32(source);
    for(unsigned i=0;i<4;++i)draw.vertices[i]=small_position(
        std::int16_t(ld16(source+4+6*i)),std::int16_t(ld16(source+6+6*i)),
        std::int16_t(ld16(source+8+6*i)),rgba);
    material(draw,0x44,rgba);publish(c,draw);c.budget-=108;c.pc=c.r[31].w[0];
}

// 1120B8 enters here after all original image/palette callbacks. The source
// record already contains projected positions; preserve its VU STQ scaling.
inline void stq(Cpu &c) {
    using namespace detail;authenticate(Author::stq);
    const auto record=c.r[17].w[0];require(span(record,152),"Native STQ source exceeds RAM");
    screen_source::Draw draw;draw.topology=scene_source::WorldTopology::strip;
    draw.fixed_uv=false;draw.textured=true;draw.blend=true;draw.count=4;
    draw.texture=texture(ld32(record+144));const auto rgba=color(record);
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
    material(draw,0x54,std::uint64_t(rgba)|(std::uint64_t(std::bit_cast<unsigned>(draw.vertices[3].q))<<32));
    if(publish_projected(c,draw,emit) && ld32(c.r[29].w[0]+32)==0x12d134)
        pointer(c.r[29].w[0]+48,record-64,draw);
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
    draw.texture=texture(image);const auto rgba=color(record+64);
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
    material(draw,0x7c,std::uint64_t(rgba)|(std::uint64_t(std::bit_cast<unsigned>(draw.vertices[3].q))<<32));
    if (image==18 && (emit[2] || emit[3]) && at1_texture_labels::projected_save_caption &&
        at1_texture_labels::startup_binding)
        at1_texture_labels::projected_save_caption(c,*at1_texture_labels::startup_binding,draw);
    if(publish_projected(c,draw,emit))pointer(stack,record,draw);
    c.budget-=208;
}

enum class HseShape { rectangle,strip,rotated_strip };
inline void projected_hse(Cpu &c,HseShape shape) {
    using namespace detail;authenticate(Author::projected_hse);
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
    screen_source::Draw draw;draw.topology=rectangle?scene_source::WorldTopology::rectangle:scene_source::WorldTopology::strip;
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
    material(draw,rectangle?0x156:0x154,std::uint64_t(rgba)|(std::uint64_t(fp::kOne)<<32));
    const bool complete=publish_projected(c,draw,emit);
    const unsigned triangles=rectangle ? (complete ? 3u : 0u) : unsigned(emit[2])|(unsigned(emit[3])<<1);
    if(triangles)at1_battle_pointer::observe_body_draw({stack,sprite,part->offset,draw.count,triangles,projected->pick_points(),alpha});
    if(complete)at1_art_trace::write(c,draw,draw.frame);
    set32(c.r[14],at1_actor_projection::ordinal(c));c.budget-=rectangle?78:94;
}
} // namespace ps2::at1_primitive_source
