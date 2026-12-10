#pragma once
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

// Both operands come from the authenticated decoded-image writer. Grow only
// over an issued column with the same affine map, including its subtexel phase.
inline bool extend_rectangle(screen_source::Primitive &prior,const screen_source::Primitive &next) {
    const auto &material=next.material;
    if(prior.frame!=next.frame || prior.texture!=next.texture || prior.context!=next.context ||
       prior.sample_u!=next.sample_u || prior.viewport_space!=next.viewport_space ||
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
