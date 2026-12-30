#pragma once

#include "effect_author.hpp"
#include "ps2/gs_types.hpp"

#include <algorithm>
#include <span>

namespace at1::textured_effect_source {

// Before GIF: the caller provides its authenticated immutable asset lease,
// not a frame/TEX0/CLUT key. Bind only authored base-level bilinear min/mag;
// actual draw filter overrides must be checked by the caller. Preserve raw
// alpha, including values above 128, for the straight-color effect sampler.
inline std::optional<effect_author::Image> decode_tim2_bilinear_material(
        std::span<const std::uint8_t> in, std::uint16_t ordinal, std::uint64_t generation) {
    constexpr std::array<std::uint8_t,8> base_linear{0x60,0x02}; // little-endian TEX1 0x260
    if (!generation || in.size()<64 || !std::equal(base_linear.begin(),base_linear.end(),in.begin()+48)) return {};
    if (in[0]!='T' || in[1]!='I' || in[2]!='M' || in[3]!='2' ||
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
        const auto stored=ps2::gs::index8_position(i);
        std::copy_n(in.data()+start+count+4*stored,4,palette[i].begin());
    }
    auto image = std::make_shared<effect_author::RgbaImage>(effect_author::RgbaImage{width, height, {}});
    image->pixels.resize(count);
    for (unsigned i=0;i<count;++i) image->pixels[i]=palette[in[start+i]];
    return effect_author::Image{ordinal, std::move(image), generation, true,
                                effect_author::Image::Sampling::straight_alpha128};
}

} // namespace at1::textured_effect_source
