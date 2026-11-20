#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>

namespace native_sprite_sampling {

// Authored one-texel-per-cell direct-color sprites use half-texel UV centers.
// Their continuous PC edge may reach the next atlas row/column even though no
// original GS sample does. Return only the centers actually sampled by those
// cells. Scaling, fractional geometry and STQ retain their existing contract.
// Ownership is checked separately: kUpscaledSource may describe a larger GS
// read envelope containing unused texture pages, so only that flag is ignored
// here. Exact rendered-source modes still cannot use this sampling contract.
inline bool unit_texel_centers(const std::uint32_t *s, const std::uint32_t *r,
                               std::array<std::uint32_t,2> &bounds) noexcept {
    const auto geometry=r[1]&~0x100u;
    if ((geometry&0x7ffu)!=1 || (s[0]&(2u|16u))!=(2u|16u) || s[14]>1) return false;
    const unsigned exponent[2]={s[15]&255u,s[15]>>8};
    if (exponent[0]>11 || exponent[1]>11) return false;
    const auto value=[](std::uint32_t u){return double(std::bit_cast<float>(u));};
    std::array<std::uint32_t,2> result{};
    for (unsigned axis=0; axis<2; ++axis) {
        const double origin=value(r[4+axis]),size=value(r[6+axis]),end=origin+size;
        const double uv0=value(r[15+axis]),uv1=value(r[18+axis]);
        if (!std::isfinite(origin) || !std::isfinite(end) || !std::isfinite(uv0) || !std::isfinite(uv1) ||
            std::abs(origin)>8192 || std::abs(end)>8192 || !size ||
            std::floor(origin)!=origin || std::floor(end)!=end || std::abs(uv1-uv0)!=std::abs(size)*16)
            return false;
        const double slope=(uv1-uv0)/size;
        const double first=(uv0+(std::min(origin,end)-origin)*slope)/16;
        const double last=(uv0+(std::max(origin,end)-1-origin)*slope)/16;
        const double lo=std::min(first,last),hi=std::max(first,last);
        if (lo<.5 || hi>double(1u<<exponent[axis])-.5 ||
            std::floor(lo)!=lo-.5 || std::floor(hi)!=hi-.5) return false;
        const unsigned mode=(s[7]>>(24+2*axis))&3u;
        const auto region=s[18+axis];
        if (mode==3 || (mode==2 && ((region&65535u)>lo || (region>>16)<hi-.5))) return false;
        result[axis]=static_cast<std::uint32_t>(lo) | (static_cast<std::uint32_t>(hi)<<16);
    }
    bounds=result;
    return true;
}

} // namespace native_sprite_sampling
