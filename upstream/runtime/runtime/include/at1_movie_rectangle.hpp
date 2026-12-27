#pragma once
#include <limits>
#include "at1_fmv_hooks.hpp"
#include "at1_screen_source.hpp"

namespace ps2::renderer::at1_fmv {
enum class Column { none, more, last };
inline Column movie_column(const Cpu &c,const screen_source::Primitive &draw) {
    if(draw.texture.image.object!=image_descriptor || c.r[31].w[0]!=0x14d554)return Column::none;
    // The movie writer saves the source column index in its prologue.
    const auto column=ld32(c.r[29].w[0]+24);
    return column+1==c.r[22].w[0]/16 ? Column::last : Column::more;
}

// An enlarged movie is one continuous image, even if a yield
// split its 16-texel columns across queue operands. Filter the *whole*
// decoded lattice, not each column. Only the movie author above assigns
// viewport placement to this descriptor. The original source registers,
// image bytes, and merged geometry stay untouched in the queue.
inline void sample_enlarged_frame(screen_source::Draw &draw) {
    if(draw.projection!=screen_source::Projection::viewport || draw.texture.image.object!=image_descriptor ||
       draw.count!=2 || draw.topology!=scene_source::WorldTopology::rectangle ||
       !draw.textured || !draw.fixed_uv || draw.linear_cell || draw.paint)return;
    const auto &a=draw.vertices[0],&b=draw.vertices[1];
    if(a.u>=b.u || a.x>=b.x)return;
    const unsigned du=b.u-a.u,dx=b.x-a.x;
    const unsigned scale=dx/du;
    // Infer only an exact integral chart of the authenticated movie writer,
    // never from the padded texture dimensions. A clipped, anisotropic or
    // fractional source keeps its original sampling.
    if(dx%du || scale<=1 || width%scale || height%scale || 8%scale)return;
    const Geometry profile{scale};
    const unsigned w=profile.decoded_width(),h=profile.decoded_height(),phase=8/scale;
    if(w%16 || ((draw.texture.tex0>>20)&63u) ||
       (1u<<((draw.texture.tex0>>26)&15u))!=std::bit_ceil(w+1) ||
       (1u<<((draw.texture.tex0>>30)&15u))!=std::bit_ceil(h) ||
       a.v!=phase || b.v!=h*16+phase || a.u%256!=phase || b.u%256!=phase ||
       b.u>w*16+phase || std::uint64_t(b.y)!=std::uint64_t(a.y)+height*16)return;
    // 14D230 uses 8/scale to center the first source sample. The native
    // linear-cell sampler expects phase eight and removes it at submission.
    for(unsigned i=0;i<2;++i) {
        draw.vertices[i].u+=8-phase;
        draw.vertices[i].v+=8-phase;
    }
    // Decoding an enlarged frame only divides these fixed viewport
    // dimensions, so the inclusive texel bounds always fit the packet.
    static_assert(width-1<=std::numeric_limits<std::uint16_t>::max() &&
                  height-1<=std::numeric_limits<std::uint16_t>::max());
    draw.linear_cell=std::array<std::uint16_t,4>{
        0,0,static_cast<std::uint16_t>(w-1),static_cast<std::uint16_t>(h-1)};
}

// Both operands come from the authenticated decoded-image writer. Grow only
// over an issued column with the same affine map, including its subtexel phase.
inline bool extend_rectangle(screen_source::Primitive &prior,const screen_source::Primitive &next) {
    const auto &material=next.material;
    if(prior.frame!=next.frame || prior.texture!=next.texture || prior.context!=next.context ||
       prior.sample_u!=next.sample_u || prior.sample_v!=next.sample_v || prior.projection!=next.projection ||
       prior.material.second_context!=material.second_context ||
       material.fields || material.contexts[0].fields || material.contexts[1].fields)return false;
    const auto &a=prior.vertices[0],&b=prior.vertices[1],&c=next.vertices[0],&d=next.vertices[1];
    if(b.x!=c.x || b.u!=c.u || a.x>=b.x || c.x>=d.x || a.u>=b.u || c.u>=d.u)return false;
    if(std::uint64_t(b.x-a.x)*(d.u-c.u)!=std::uint64_t(d.x-c.x)*(b.u-a.u))return false;
    // The movie writer supplies fixed UVs, constant tint/depth and Q=1.
    if(a.y!=c.y || b.y!=d.y || a.v!=c.v || b.v!=d.v ||
       a.z!=b.z || a.z!=c.z || a.z!=d.z ||
       a.rgba!=b.rgba || a.rgba!=c.rgba || a.rgba!=d.rgba)return false;
    prior.vertices[1]=d;
    return true;
}
}
