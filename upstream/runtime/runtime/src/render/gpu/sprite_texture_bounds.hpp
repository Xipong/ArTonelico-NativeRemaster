#pragma once
#include "ps2/native_raster_state.hpp"
#include "native_raster_shape.hpp"
#include "ps2/source_material_program.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <span>

namespace native_sprite_sampling {
namespace raster_word=ps2::renderer::gpu::hw::raster_word;

// The source author qualifies the chart; all native consumers encode the
// same footprint. A chart describes sampling, not an atlas/resource name.
enum class Chart { point_samples, linear_centers, source_cells, continuous_uv, replacement_samples };
struct Footprint {
    std::array<std::uint32_t,2> bounds{};
    Chart chart{Chart::point_samples};
    std::array<std::int32_t,2> offset{};
    unsigned mirror_axes{};
    unsigned scale{1};

    void apply(std::uint32_t *setup,unsigned drawable_width=0) const noexcept {
        if(chart==Chart::replacement_samples) {
            setup[raster_word::source_flags]=4u;setup[raster_word::chart+1]=bounds[0];setup[raster_word::chart+2]=bounds[1];
            return;
        }
        setup[raster_word::source_flags]=chart==Chart::linear_centers ? 32u : 4u;
        setup[raster_word::chart]=bounds[0];setup[raster_word::chart+1]=bounds[1];
        if(chart==Chart::continuous_uv)setup[raster_word::source_flags]|=262144u;
        if(chart!=Chart::source_cells)return;
        setup[raster_word::source_flags]|=64u|(mirror_axes&1u ? 1024u : 0u)|(mirror_axes&2u ? 8192u : 0u)|
            (scale==2 ? 16384u : 0u);
        setup[raster_word::chart+2]=std::bit_cast<std::uint32_t>(offset[0]);
        setup[raster_word::chart+3]=std::bit_cast<std::uint32_t>(offset[1]);
        setup[raster_word::chart+4]=drawable_width;setup[raster_word::chart+5]=std::uint32_t(setup[raster_word::projection]!=0u);
    }
};
inline std::uint32_t point_span(float origin,float size,float uv0,float uv1) noexcept {
    const float begin=std::ceil(std::min(origin,origin+size));
    const float end=std::ceil(std::max(origin,origin+size))-1.0f;
    // Dividing the position first can round a texel boundary down (e.g.
    // 41 * (1 / 41)). Keep the products of fixed-point XY and UV exact
    // until the final division, including when the corners are reversed.
    const auto sample=[&](float pixel) {
        const double numerator=double(uv0)*size+(double(uv1)-uv0)*(double(pixel)-origin);
        return static_cast<std::uint32_t>(std::floor(numerator/(16.0*size)));
    };
    const auto first=sample(begin),last=sample(end);
    return std::min(first,last)|(std::max(first,last)<<16);
}
inline std::uint32_t continuous_span(float uv0,float uv1) noexcept {
    const auto low=std::clamp(int(std::floor(std::min(uv0,uv1))),0,65535);
    const auto high=std::clamp(int(std::ceil(std::max(uv0,uv1)))-1,low,65535);
    return std::uint32_t(low)|(std::uint32_t(high)<<16);
}
// A certified atlas cell owns inclusive texel indices. Constrain the taps,
// not the vertex UVs: interpolation inside the cell must keep its phase.
// Preserve independent bitwise addressing and narrower authored regions.
inline void apply_atlas_cell(std::uint32_t *s,const std::array<std::int32_t,4> &cell) noexcept {
    constexpr unsigned required=2u|16u|16384u;
    if((s[0]&required)!=required || s[raster_word::mip_policy])return;
    const auto [left,top,right,bottom]=cell;
    const unsigned tw=s[15]&255u,th=s[15]>>8;
    if(tw>10 || th>10 || left<0 || top<0 || left>right || top>bottom ||
       right>=(1<<tw) || bottom>=(1<<th))return;
    for(unsigned axis=0;axis<2;++axis) {
        const unsigned shift=24+2*axis,mode=(s[7]>>shift)&3u;
        const auto lo=unsigned(cell[axis]),hi=unsigned(cell[axis+2]);
        auto &bounds=s[18+axis];
        if(mode==3 || (mode==2 && ((bounds&65535u)>lo || (bounds>>16)<hi)))continue;
        s[7]=(s[7]&~(3u<<shift))|(2u<<shift);
        bounds=lo|(hi<<16);
    }
}

// A TEX1 policy may only switch the level-zero filter. Replacements
// always have one level. Leave actual mip chains to their own sampler.
inline bool level_zero_policy(std::uint32_t policy,bool replacement) noexcept {
    return replacement || !ps2::renderer::material_program::mip_top(policy);
}

// Each word carries a half-open interval from the source writer. A split
// panel or either triangle of a rotated quad inherits the entire cell.
inline void apply_sprite_cell(std::uint32_t *s,std::uint32_t u,std::uint32_t v,bool replacement) noexcept {
    if((u&65535u)>=(u>>16) || (v && (v&65535u)>=(v>>16)))return;
    const std::array bounds{u-65536u,v?v-65536u:0xffff0000u};
    if(!v) {
        Footprint{bounds,Chart::linear_centers}.apply(s);
        return;
    }
    const auto policy=s[raster_word::mip_policy];
    if((s[0]&(2u|16u))!=(2u|16u) || !level_zero_policy(policy,replacement))return;
    const unsigned tw=s[15]&255u,th=s[15]>>8;
    if(tw>10 || th>10)return;
    if(!policy && (s[0]&16384u) && (u>>16)<=(1u<<tw) && (v>>16)<=(1u<<th)) {
        apply_atlas_cell(s,{int(u&65535u),int(v&65535u),int(bounds[0]>>16),int(bounds[1]>>16)});
        return;
    }
    // Region-clamp addresses a physical page. A mirror in a later repeat
    // period must instead clamp in its original coordinates before repeat.
    for(unsigned axis=0;axis<2;++axis) {
        const auto mode=(s[7]>>(24+2*axis))&3u;
        const auto shift=axis ? th : tw;
        const auto first=bounds[axis]&65535u,last=bounds[axis]>>16;
        if(mode>=2 || (first>>shift)!=(last>>shift) || (mode==1 && last>=(1u<<shift)))return;
    }
    Footprint{bounds,replacement ? Chart::replacement_samples : Chart::linear_centers}.apply(s);
}

// These are the immutable source vertex UV extrema, after the authored
// texture address policy has been selected. A bilinear tap can reach a
// neighboring row or column on either side. Keep a whole repeat axis when
// the interval crosses its seam; the original address rules remain intact.
inline bool atlas_opacity_taps(const std::uint32_t *s,
        const std::array<float,4> &uv,std::array<unsigned,4> &taps) noexcept {
    constexpr unsigned required=2u|16u|16384u;
    if ((s[0]&required)!=required || s[raster_word::mip_policy] || (s[raster_word::source_flags]&~(1048576u|262144u|4u))) return false;
    for (unsigned axis=0;axis<2;++axis) {
        const auto first=uv[axis],last=uv[axis+2];
        const auto exponent=(s[15]>>(8*axis))&255u;
        if (!(first>=-4096.f && last<=4096.f && first<=last) || exponent>11) return false;
        int lo=int(std::floor(first))-1,hi=int(std::ceil(last));
        const int extent=1u<<exponent;
        const auto mode=(s[7]>>(24+2*axis))&3u;
        const auto region=s[18+axis];
        const int mn=region&65535u,mx=region>>16;
        if (mode==3u) {
            lo=mx;hi=mn|mx;
        } else if (mode==2u) {
            if (mn>mx) return false;
            lo=std::clamp(lo,mn,mx);hi=std::clamp(hi,mn,mx);
        } else if (mode==0u && (lo<0 || hi>=extent)) {
            lo=0;hi=extent-1;
        } else {
            lo=std::clamp(lo,0,extent-1);hi=std::clamp(hi,0,extent-1);
        }
        taps[axis]=unsigned(lo);taps[axis+2]=unsigned(hi);
    }
    return true;
}

namespace detail {
inline bool sprite_format(unsigned psm) noexcept {
    return psm==0 || psm==1 || psm==2 || psm==0xau || psm==0x13u ||
           psm==0x14u || psm==0x1bu || psm==0x24u || psm==0x2cu;
}

// Authored one-texel-per-cell sprites use half-texel UV centers.
// Their continuous PC edge may reach the next atlas row/column even though no
// original GS sample does. Return only the centers actually sampled by those
// cells. Scaling, fractional geometry and STQ retain their existing contract.
// Ownership is checked separately: kUpscaledSource may describe a larger GS
// read envelope containing unused texture pages, so only that flag is ignored
// here. Exact rendered-source modes still cannot use this sampling contract.
inline bool unit_texel_centers(const std::uint32_t *s, const ps2::renderer::gpu::hw::ScenePrimitive &r,
                               std::array<std::uint32_t,2> &bounds,
                               unsigned repeat_axes = 0,bool point_indices = false) noexcept {
    const auto provenance=r.provenance&~0x100u;
    if ((r.kind()!=ps2::renderer::gpu::hw::ScenePrimitive::Kind::rectangle || (provenance&0x700u)) || (s[0]&(2u|16u))!=(2u|16u)) return false;
    const unsigned exponent[2]={s[15]&255u,s[15]>>8};
    if (exponent[0]>11 || exponent[1]>11) return false;
    std::array<std::uint32_t,2> result{};
    for (unsigned axis=0; axis<2; ++axis) {
        const double origin=r.rectangle().origin[axis],size=r.rectangle().extent[axis],end=origin+size;
        const double uv0=r.stq[0][axis],uv1=r.stq[1][axis];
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
        // The mirrored writer can add a whole texture extent to both ends.
        // Normalize a shared repeat period of the covered centers only;
        // a sprite that actually crosses the wrap is not a bounded span.
        const double period=(repeat_axes&(1u<<axis)) && mode==0 && lo>=extent ?
            std::floor(lo/extent)*extent : 0.;
        lo-=period; hi-=period;
        if (lo<.5 || hi>extent-.5 || std::floor(lo)!=lo-.5 || std::floor(hi)!=hi-.5) return false;
        const auto region=s[18+axis];
        if (mode==3 || (mode==2 && ((region&65535u)>lo || (region>>16)<hi-.5))) return false;
        // Point cells reconstruct wrapped indices from XY. UV charts
        // clamp interpolated UV *before* wrapping and need the original
        // period, or a mirrored strip collapses to a single edge texel.
        if (!point_indices) {
            lo+=period;hi+=period;
            if (hi>=65536.) return false;
        }
        result[axis]=static_cast<std::uint32_t>(lo) | (static_cast<std::uint32_t>(hi)<<16);
    }
    bounds=result;
    return true;
}
} // namespace detail

inline bool unit_texel_centers(const std::uint32_t *s, const ps2::renderer::gpu::hw::ScenePrimitive &r,
                               std::array<std::uint32_t,2> &bounds) noexcept {
    return s[14]<=1 && detail::unit_texel_centers(s,r,bounds);
}

// The static CT32/24 path covers unshifted coordinates. Indexed, 16-bit
// and repeat-shifted mirrored sprites can own the same level-zero footprint.
inline bool linear_sprite_centers(const std::uint32_t *s, const ps2::renderer::gpu::hw::ScenePrimitive &r,
                                  std::array<std::uint32_t,2> &bounds,bool mixed_filter=false) noexcept {
    if ((!(s[0]&16384u) && !mixed_filter) || !detail::sprite_format(s[14]) || r.effect ||
        (r.provenance&ps2::renderer::gpu::hw::kSceneRenderedTexture)) return false;
    // A common repeat period is valid on either axis in either corner
    // order. The covered centers still have to fit in that single period.
    return detail::unit_texel_centers(s,r,bounds,3u);
}

// Crops have their own offset and extent. Only a whole-page replacement
// shares the original sprite's texel indices, including its repeat period.
inline bool replacement_page(const std::uint32_t *s,std::span<const std::uint32_t> image) noexcept {
    const unsigned tw=s[15]&255u,th=s[15]>>8;
    return image.size()>=6 && !image[2] && !image[3] && tw<=11 && th<=11 &&
           image[4]==(1u<<tw) && image[5]==(1u<<th);
}

// A 2x point-sampled film strip places its first tap .25 texel after an
// integer texel boundary. Both logical destination cells belong to that
// texel; shifting to the hardware sample centre must not advance the second.
inline bool doubled_point_texel_centers(const std::uint32_t *s, const ps2::renderer::gpu::hw::ScenePrimitive &r,
                                       std::array<std::uint32_t,2> &bounds) noexcept {
    if (s[14]>1 || (r.kind()!=ps2::renderer::gpu::hw::ScenePrimitive::Kind::rectangle || (r.provenance&0x600u)) || (s[0]&(2u|16u|16384u))!=(2u|16u)) return false;
    auto result=std::array<std::uint32_t,2>{};
    for (unsigned axis=0;axis<2;++axis) {
        const auto x=r.rectangle().origin[axis],d=r.rectangle().extent[axis];
        const auto u0=r.stq[0][axis]/16, u1=r.stq[1][axis]/16;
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

// Every proven unit-scale point sprite samples one source texel per cell.
// Interpolating its half-texel endpoints can cross an integer boundary because
// of raster interpolation rounding, even for an opaque DECAL. Recover the
// cell from the destination sample instead. Blend, palette format and depth
// control the result after sampling and cannot change this coordinate rule.
// Type-3 sprites can mirror either axis without changing their geometry.
inline bool point_cells(const std::uint32_t *s, const ps2::renderer::gpu::hw::ScenePrimitive &r,
                                    std::array<std::uint32_t,2> &bounds,
                                    std::array<std::int32_t,2> &offset, unsigned &mirror_axes) noexcept {
    constexpr unsigned required=2u|16u, bilinear=16384u;
    if (r.kind()!=ps2::renderer::gpu::hw::ScenePrimitive::Kind::rectangle ||
        (s[0]&(required|bilinear))!=required || !detail::sprite_format(s[14])) return false;
    const unsigned mirrored=unsigned(r.stq[1][0]<r.stq[0][0])|(unsigned(r.stq[1][1]<r.stq[0][1])<<1);
    if (!(r.rectangle().extent[0]>0 && r.rectangle().extent[1]>0) ||
        !detail::unit_texel_centers(s,r,bounds,mirrored,true)) return false;
    mirror_axes=mirrored;
    const auto x=static_cast<std::int32_t>(r.rectangle().origin[0]), y=static_cast<std::int32_t>(r.rectangle().origin[1]);
    offset[0]=(mirrored&1u) ? static_cast<std::int32_t>(bounds[0]>>16)+x :
                            static_cast<std::int32_t>(bounds[0]&65535u)-x;
    offset[1]=(mirrored&2u) ? static_cast<std::int32_t>(bounds[1]>>16)+y :
                            static_cast<std::int32_t>(bounds[1]&65535u)-y;
    return true;
}

} // namespace native_sprite_sampling
