#pragma once

#include "effect_plain_recipe.hpp"

namespace at1::effect_recipe::detail {

// The special HSE owners pass selector zero to 0x17b454. Its projected
// branch shares the existing composer; its direct screen branch instead
// emits 0x1119f0 and computes depth using the source EE arithmetic below.
// This function authors geometry only. The caller supplies inherited
// filtering, target encoding and material/write policies.
inline std::optional<model::SurfaceDraw> special_surface(const Actor &a,bool half,
        const Source &source,model::SurfaceId surface) {
    if (bit(a.flags,5)) return projected_plain({a,0,false,false},half,source,surface);
    if (a.material.rgba[3]>128 || !std::isfinite(a.sx) || !std::isfinite(a.sy) || a.z<=0) return {};
    auto material=a.material.resolve();
    if (!material) return {};
    material->coverage=model::Material::Coverage::nonzero_color_or_alpha;
    std::uint32_t fcr{};
    const auto word=[](float value){return std::bit_cast<std::uint32_t>(value);};
    const auto integer=[](std::int32_t value){return fp::cvt_s_w(std::bit_cast<std::uint32_t>(value));};
    const auto trunc=[](std::uint32_t value){return std::bit_cast<std::int32_t>(fp::cvt_w_s(value));};
    const auto mul=[&](auto x,auto y){return fp::ee::mul(fcr,x,y);};
    const auto add=[&](auto x,auto y){return fp::ee::add(fcr,x,y);};
    const auto sub=[&](auto x,auto y){return fp::ee::sub(fcr,x,y);};
    const int w=trunc(mul(integer(256),word(a.sx))),h=trunc(mul(integer(256),word(a.sy)));
    if (w<=0 || h<=0 || w>4096 || h>4096) return {};
    const int width=half ? w*2 : w,height=half ? h*2 : h;
    const int x=a.x-width/2;
    const int y=half ? a.y-height/2 :
        trunc(add(integer(a.y-h/2-96),mul(integer(96),sub(word(1.f),word(a.sy)))));
    // ELF 0xa782dc=0x47000000, 0xa782e0=0xc2fc6633. Retain the
    // SUB/MUL/ADD/DIV sequence at 0x17b650..0x17b67c, including its
    // intermediate rounding and final source CVT.W rather than a host FMA.
    constexpr std::uint32_t center=0x47000000,scale=0xc2fc6633;
    const auto source_z=integer(a.z);
    const auto z=trunc(fp::ee::div(fcr,add(mul(sub(source_z,center),scale),center),source_z));
    if (z<0 || z>65535) return {};
    const auto left=(x+1728)*16,top=(y+1824)*16;
    const auto right=(x+width+1728)*16,bottom=(y+height+1824)*16;
    // These are original packed 16-bit coordinates. A wrapped endpoint
    // changes the rectangle; leave that branch with its source owner.
    if (left<0 || top<0 || right>65535 || bottom>65535) return {};
    model::SurfaceDraw draw;
    draw.source=surface;draw.scissor=source.scissor;draw.material=*material;
    draw.sprites.push_back({{{{left,top,z,8,8},{right,bottom,z,4104,4104}}},false});
    return draw;
}

} // namespace at1::effect_recipe::detail
