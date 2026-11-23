#pragma once

#include "effect_author.hpp"
#include "../../../runtime/include/ps2/fpu.hpp" // source-precision transform; no runtime state

#include <algorithm>
#include <bit>
#include <cmath>
#include <span>

namespace at1::textured_effect_source {

namespace detail {
// Narrow single-picture linear TIM2 T8 / RGBA32 CLUT256, CSM1, no mipmaps.
// Only the decoded image crosses into the painter; no TEX0, VRAM or CLUT state.
inline std::optional<effect_author::RgbaImage> decode_tim2_pixels(std::span<const std::uint8_t> in,
                                                                 bool coverage_alpha) {
    if (in.size()<64 || in[0]!='T' || in[1]!='I' || in[2]!='M' || in[3]!='2' ||
        (in[4]!=3 && in[4]!=4) || in[5]!=0 || in[6]!=1 || in[7]!=0) return {};
    const auto u16=[&](unsigned p) { return unsigned(in[p]) | (unsigned(in[p+1])<<8); };
    const auto u32=[&](unsigned p) { return u16(p) | (std::uint32_t(u16(p+2))<<16); };
    const auto total=u32(16), clut=u32(20), count=u32(24), header=u16(28);
    const auto width=u16(36), height=u16(38);
    const auto tex0=std::uint64_t(u32(40)) | (std::uint64_t(u32(44))<<32);
    if (in[32]!=0 || in[33]!=1 || in[34]!=3 || in[35]!=5 || u16(30)!=256 || clut!=1024 ||
        ((tex0>>20)&63)!=19 || ((tex0>>51)&1023)!=0 ||
        width!=(1u<<((tex0>>26)&15)) || height!=(1u<<((tex0>>30)&15)) ||
        width>1024 || height>1024 || count!=width*height || header<48 || header%16 ||
        total!=std::uint64_t(header)+count+clut || in.size()!=std::uint64_t(16)+total) return {};
    const auto start=16+header;
    std::array<hse_source::Pixel,256> palette;
    for (unsigned i=0;i<palette.size();++i) {
        // CSM1's 16x16 stored palette exchanges bits 3 and 4, unlike TIM8.
        const auto stored=(i&~0x18u)|((i&8)<<1)|((i&16)>>1);
        std::copy_n(in.data()+start+count+4*stored,4,palette[i].begin());
        if (coverage_alpha) {
            auto &a=palette[i][3];
            if (a>128) return {};
            a=static_cast<std::uint8_t>((unsigned(a)*255+64)/128);
        }
    }
    effect_author::RgbaImage out{width,height,{}};
    out.pixels.resize(count);
    for (unsigned i=0;i<count;++i) out.pixels[i]=palette[in[start+i]];
    return out;
}
} // namespace detail

inline std::optional<effect_author::RgbaImage> decode_tim2(std::span<const std::uint8_t> in) {
    return detail::decode_tim2_pixels(in,true);
}

// Before GIF: the caller provides its authenticated immutable asset lease,
// not a frame/TEX0/CLUT key. Bind only authored base-level bilinear min/mag;
// actual draw filter overrides must be checked by the caller. Preserve raw
// alpha, including values above 128, for the straight-color effect sampler.
inline std::optional<effect_author::Image> decode_tim2_bilinear_material(
        std::span<const std::uint8_t> in, std::uint16_t ordinal, std::uint64_t generation) {
    constexpr std::array<std::uint8_t,8> base_linear{0x60,0x02}; // little-endian TEX1 0x260
    if (!generation || in.size()<64 || !std::equal(base_linear.begin(),base_linear.end(),in.begin()+48)) return {};
    auto pixels=detail::decode_tim2_pixels(in,false);
    if (!pixels) return {};
    return effect_author::Image{ordinal,std::make_shared<const effect_author::RgbaImage>(std::move(*pixels)),
                               generation,true,effect_author::Image::Sampling::straight_alpha128};
}

struct Corner {
    std::array<float,4> position; // local homogeneous source coordinates
    float s{},t{}; // straight normalized texture coordinates, before ST/Q
};
using Matrix = std::array<std::array<float,4>,4>;

// 0x15873c consumes the four local corners and composed source camera columns
// (vf20..23) independently of texture setup or the packet writer. XY is
// truncated to the source 1/16 grid and Z to integer depth. The native affine
// quad represents the subset where the original integral ST/Q divisor is
// constant across all four corners. Refuse varying Q instead of changing it.
inline std::optional<effect_author::ImageQuad> make_quad(effect_author::SurfaceId target,
        const effect_author::Image &image, const std::array<Corner,4> &corners,
        const Matrix &columns, std::array<std::uint8_t,4> rgba, effect_author::Material::Blend blend) noexcept {
    namespace fp=ps2::fp;
    const auto *owned=std::get_if<effect_author::Image::Rgba>(&image.pixels);
    if (!owned || !*owned || !(*owned)->width || !(*owned)->height ||
        std::uint64_t((*owned)->width)*(*owned)->height!=(*owned)->pixels.size() || rgba[3]>128 ||
        (blend!=effect_author::Material::Blend::source_over && blend!=effect_author::Material::Blend::additive)) return {};
    const auto word=[](float f) { return std::bit_cast<std::uint32_t>(f); };
    for (const auto &column:columns)
        if (!std::ranges::all_of(column,[](float v) { return std::isfinite(v); })) return {};
    effect_author::ImageQuad result{target,image.ordinal,{},effect_author::Material::from_alpha128_tint(rgba,blend),{}};
    std::int32_t first_w{};
    for (unsigned i=0;i<corners.size();++i) {
        const auto &p=corners[i];
        if (!std::ranges::all_of(p.position,[](float v) { return std::isfinite(v); }) ||
            !(p.s>=0.f && p.s<=1.f && p.t>=0.f && p.t<=1.f)) return {};
        std::array<std::uint32_t,4> xyzw;
        for (unsigned j=0;j<xyzw.size();++j) {
            auto acc=fp::mul(word(columns[0][j]),word(p.position[0]));
            for (unsigned k=1;k<4;++k) acc=fp::add(acc,fp::mul(word(columns[k][j]),word(p.position[k])));
            xyzw[j]=acc;
        }
        const auto q=fp::div(fp::kOne,xyzw[3]);
        if (q.invalid || (xyzw[3]&fp::kSign)) return {};
        const auto w=std::bit_cast<std::int32_t>(fp::to_fixed(xyzw[3],0));
        if (w<=0 || (i && w!=first_w)) return {};
        first_w=w;
        const auto component=[&](unsigned j,int fraction) {
            return std::bit_cast<std::int32_t>(fp::to_fixed(fp::mul(xyzw[j],q.value),fraction));
        };
        const auto x=component(0,4), y=component(1,4), z=component(2,0);
        const auto s=double(p.s)*16*(*owned)->width, t=double(p.t)*16*(*owned)->height;
        if (x<0 || x>65535 || y<0 || y>65535 || z<0 || s>INT32_MAX || t>INT32_MAX ||
            s!=std::trunc(s) || t!=std::trunc(t)) return {};
        result.vertices[i]={x,y,z,static_cast<std::int32_t>(s),static_cast<std::int32_t>(t)};
    }
    return result;
}

} // namespace at1::textured_effect_source
