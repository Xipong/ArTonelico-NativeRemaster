#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>

namespace native_sprite_sampling {

namespace detail {
// Authored one-texel-per-cell sprites use half-texel UV centers.
// Their continuous PC edge may reach the next atlas row/column even though no
// original GS sample does. Return only the centers actually sampled by those
// cells. Scaling, fractional geometry and STQ retain their existing contract.
// Ownership is checked separately: kUpscaledSource may describe a larger GS
// read envelope containing unused texture pages, so only that flag is ignored
// here. Exact rendered-source modes still cannot use this sampling contract.
inline bool unit_texel_centers(const std::uint32_t *s, const std::uint32_t *r,
                               std::array<std::uint32_t,2> &bounds,
                               bool repeat_u_period = false) noexcept {
    const auto geometry=r[1]&~0x100u;
    if ((geometry&0x7ffu)!=1 || (s[0]&(2u|16u))!=(2u|16u)) return false;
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
        double lo=std::min(first,last),hi=std::max(first,last);
        const unsigned mode=(s[7]>>(24+2*axis))&3u;
        const double extent=double(1u<<exponent[axis]);
        // The mirrored writer can add a whole texture width to both ends.
        // Normalize a shared repeat period of the covered centers only;
        // a sprite that actually crosses the wrap is not a bounded span.
        if (axis==0 && repeat_u_period && mode==0 && lo>=extent) {
            const double period=std::floor(lo/extent)*extent;
            lo-=period; hi-=period;
        }
        if (lo<.5 || hi>extent-.5 || std::floor(lo)!=lo-.5 || std::floor(hi)!=hi-.5) return false;
        const auto region=s[18+axis];
        if (mode==3 || (mode==2 && ((region&65535u)>lo || (region>>16)<hi-.5))) return false;
        result[axis]=static_cast<std::uint32_t>(lo) | (static_cast<std::uint32_t>(hi)<<16);
    }
    bounds=result;
    return true;
}
} // namespace detail

inline bool unit_texel_centers(const std::uint32_t *s, const std::uint32_t *r,
                               std::array<std::uint32_t,2> &bounds) noexcept {
    return s[14]<=1 && detail::unit_texel_centers(s,r,bounds);
}

// A 2x point-sampled film strip places its first tap .25 texel after an
// integer texel boundary. Both logical destination cells belong to that
// texel; shifting to the hardware sample centre must not advance the second.
inline bool doubled_point_texel_centers(const std::uint32_t *s, const std::uint32_t *r,
                                       std::array<std::uint32_t,2> &bounds) noexcept {
    if (s[14]>1 || (r[1]&0x6ffu)!=1 || (s[0]&(2u|16u|16384u))!=(2u|16u)) return false;
    auto result=std::array<std::uint32_t,2>{};
    for (unsigned axis=0;axis<2;++axis) {
        const auto x=std::bit_cast<float>(r[4+axis]),d=std::bit_cast<float>(r[6+axis]);
        const auto u0=std::bit_cast<float>(r[15+axis])/16, u1=std::bit_cast<float>(r[18+axis])/16;
        const auto exp=(s[15]>>(8*axis))&255u;
        const auto mode=(s[7]>>(24+axis*2))&3u;
        if (!(x>=-8192 && x<=8192 && std::floor(x)==x && d>0 && d<=4096 &&
              std::floor(d/2)==d/2 && u0>=.25f && u1-u0==d/2 &&
              std::floor(u0)==u0-.25f && exp<=11 && u1<=(1u<<exp)+.25f && mode<2)) return false;
        result[axis]=std::uint32_t(u0) | ((std::uint32_t(u1)-1u)<<16);
    }
    bounds=result;
    return true;
}

// In a source-over pair such as Lyner's cutout and expression, the opaque
// GS cell ends where the next starts. Continuous v+0.5 reads the transparent
// texel early, before the adjacent expression quad begins. Type-3 portraits
// mirror U without changing geometry or V. Admit only proven unit-scale,
// point-sampled CT32-CLUT layers with the complete cell span in the page.
inline constexpr unsigned kSceneIndexedMirrorU = 1024u; // native setup word 41
inline bool indexed_composite_cells(const std::uint32_t *s, const std::uint32_t *r,
                                    std::array<std::uint32_t,2> &bounds,
                                    std::array<std::int32_t,2> &offset, bool &mirror_u) noexcept {
    constexpr unsigned required=2u|8u|16u|8192u, unsupported=4u|64u|128u|1024u|16384u;
    if ((s[0]&(required|unsupported))!=required || s[3]!=1 || s[16]!=0 ||
        (s[14]!=0x13 && s[14]!=0x1b) || ((s[7]>>12)&0xffu)!=0x44u ||
        ((s[7]>>20)&3u)>1 || ((s[0]&512u) && (((s[7]>>8)&3u)!=1 || !(s[0]&32u)))) return false;
    const auto f=[](std::uint32_t u){return std::bit_cast<float>(u);};
    const bool mirrored=f(r[18])<f(r[15]);
    if (!(f(r[6])>0 && f(r[7])>0 && f(r[19])>f(r[16])) ||
        !detail::unit_texel_centers(s,r,bounds,mirrored)) return false;
    mirror_u=mirrored;
    const auto x=static_cast<std::int32_t>(f(r[4])), y=static_cast<std::int32_t>(f(r[5]));
    offset[0]=mirror_u ? static_cast<std::int32_t>(bounds[0]>>16)+x :
                         static_cast<std::int32_t>(bounds[0]&65535u)-x;
    offset[1]=static_cast<std::int32_t>(bounds[1]&65535u)-y;
    return true;
}

// The rectangle is supplied by the producer, not inferred from naked UV+
// texture identity. Match all three vertices before restricting U taps.
template<class Cell,class Vertex>
inline bool atlas_cell_u(const std::uint32_t *s, const Cell &cell, const Vertex *v,
                         std::array<std::uint32_t,2> &result) noexcept {
    const unsigned left=cell.left, top=cell.top, right=cell.right, bottom=cell.bottom;
    constexpr unsigned required=2u|16u|16384u;
    if ((s[0]&required)!=required || s[14]!=0x13u) return false;
    const unsigned tw=s[15]&255u, th=s[15]>>8;
    if (tw>10 || th>10 || left>right || top>bottom || right>1022 || bottom>1022 ||
        right>=(1u<<tw) || bottom>=(1u<<th)) return false;
    const auto mode=(s[7]>>24)&3u;
    if (mode==3 || (mode==2 && ((s[18]&65535u)>left || (s[18]>>16)<right))) return false;
    unsigned seen=0;
    for (unsigned i=0;i<3;++i) {
        if ((v[i].u != left*16 && v[i].u != (right+1)*16) ||
            (v[i].v != top*16 && v[i].v != (bottom+1)*16)) return false;
        const unsigned bit=1u<<((v[i].u != left*16) | ((v[i].v != top*16)<<1));
        if (seen&bit) return false;
        seen|=bit;
    }
    result={(s[7]&~(3u<<24))|(2u<<24),left|(right<<16)};
    return true;
}

} // namespace native_sprite_sampling
