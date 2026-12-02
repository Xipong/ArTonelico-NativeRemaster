#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace at1::hse_source {

// Authored per-part fade, shared by every native HSE draw.
constexpr std::uint8_t part_alpha(std::uint8_t alpha,std::uint32_t part_flags) noexcept {
    return static_cast<std::uint8_t>(unsigned(alpha)*(128-((part_flags&1023)>>3))/128);
}

// Source coordinates, before actor scale, camera projection and render setup.
// Keep the exact asset byte origin for each part. Image IDs come from the
// original actor slot table, not the animation ordinal or a VRAM address.
struct Part {
    std::uint32_t offset{}, flags{}, size_flags{};
    std::uint16_t image{}, u{}, v{}, width{}, height{}, rotation{};
    std::int16_t x{}, y{}, x_scale{}, y_scale{};
};

struct Pose {
    unsigned cel_count{}, group{}, duration{};
    std::int16_t x{}, y{};
    std::vector<Part> parts;
};

// Mirrors the HSE parser at boot.elf:12ae30 and the source selection at
// 12638c..1264d8, without producing GIF state or reading GS memory.
inline std::optional<Pose> pose(std::span<const std::uint8_t> src, unsigned cel,
                               std::span<const std::int16_t> image_slots) {
    if (src.size()<12 || src.size()>(1u<<20) || src[0]!='H' || src[1]!='S' || src[2]!='E') return {};
    const auto u16=[&](unsigned i) { return unsigned(src[i])|(unsigned(src[i+1])<<8); };
    const auto u32=[&](unsigned i) { return std::uint32_t(u16(i))|(std::uint32_t(u16(i+2))<<16); };
    const auto s16=[&](unsigned i) { return static_cast<std::int16_t>(u16(i)); };
    const auto aligned=[](unsigned n) { return (n+3)&~3u; };
    const unsigned cels=src[3], groups=src[4], commands=u16(8);
    if (!cels || cels>commands || cel>=cels || !groups || groups>127 || commands>128) return {};
    const unsigned counts_at=12+aligned(commands*10), parts_at=counts_at+aligned(groups);
    if (parts_at>src.size()) return {};
    const unsigned cmd=12+cel*10, wanted=u16(cmd);
    if (wanted>=groups) return {};
    unsigned first=0, total=0;
    for (unsigned g=0;g<groups;++g) {
        if (g==wanted) first=total;
        if (src[counts_at+g]>127) return {};
        total+=src[counts_at+g];
    }
    if (parts_at+28*total!=src.size()) return {};
    Pose result{cels,wanted,u16(cmd+2),s16(cmd+6),s16(cmd+8),{}};
    for (unsigned i=0;i<src[counts_at+wanted];++i) {
        const unsigned at=parts_at+28*(first+i), flags=u32(at+20), form=u32(at+8);
        const unsigned slot=(flags>>14)&31;
        if (slot>=image_slots.size() || image_slots[slot]<0) return {};
        const unsigned square=form>>28;
        result.parts.push_back({at,flags,form,static_cast<std::uint16_t>(image_slots[slot]),
            static_cast<std::uint16_t>(u16(at)),static_cast<std::uint16_t>(u16(at+2)),
            static_cast<std::uint16_t>(square?square*8:u16(at+12)),
            static_cast<std::uint16_t>(square?square*8:u16(at+14)),
            static_cast<std::uint16_t>(u16(at+16)),s16(at+4),s16(at+6),s16(at+24),s16(at+26)});
    }
    return result;
}

// Narrow original TIM8 layout used by the HSE source. Preserve palette words
// in image-index order. Any alpha/material interpretation stays with caller.
struct IndexedImage {
    static constexpr unsigned width=256,height=256;
    std::array<std::uint16_t,256> palette{};
    std::vector<std::uint8_t> indices;
};

inline std::optional<IndexedImage> tim8(std::span<const std::uint8_t> src) {
    constexpr std::array<std::uint8_t,20> pal{16,0,0,0,9,0,0,0,12,2,0,0,0,0,0,0,0,1,1,0};
    constexpr std::array<std::uint8_t,12> img{12,0,1,0,0,0,0,0,128,0,0,1};
    if (src.size()!=66080) return {};
    for (unsigned i=0;i<pal.size();++i) if (src[i]!=pal[i]) return {};
    for (unsigned i=0;i<img.size();++i) if (src[532+i]!=img[i]) return {};
    IndexedImage result;
    for (unsigned i=0;i<256;++i) result.palette[i]=std::uint16_t(src[20+2*i])|(std::uint16_t(src[21+2*i])<<8);
    result.indices.assign(src.begin()+544,src.end());
    return result;
}

// Opacity is authored by the material, not inferred from the sprite or the
// atlas. In particular, a palette entry with RGB=0 and bit 15 set is not a
// clear texel. Expansion defaults to straight RGBA8; an immutable upload may
// instead premultiply the palette before looking up the image's pixels.
struct Opacity {
    std::uint8_t zero, unflagged, flagged;
};
using Pixel = std::array<std::uint8_t,4>;
enum class AlphaEncoding { straight, premultiplied };

inline bool expand(const IndexedImage &source, Opacity opacity, std::span<Pixel> pixels,
                   AlphaEncoding encoding=AlphaEncoding::straight) noexcept {
    constexpr auto count = IndexedImage::width * IndexedImage::height;
    if (source.indices.size()!=count || pixels.size()!=count ||
        (encoding!=AlphaEncoding::straight && encoding!=AlphaEncoding::premultiplied)) return false;
    std::array<Pixel,256> colors;
    const auto expand5=[](unsigned value) {
        value &= 31;
        // A PSMCT16 CLUT supplies the high five bits of each RGB channel.
        return static_cast<std::uint8_t>(value<<3);
    };
    for (unsigned i=0;i<colors.size();++i) {
        const auto value=source.palette[i];
        colors[i]={expand5(value),expand5(value>>5),expand5(value>>10),
            value&0x8000 ? opacity.flagged : value ? opacity.unflagged : opacity.zero};
        if (encoding==AlphaEncoding::premultiplied)
            for (unsigned channel=0;channel<3;++channel)
                colors[i][channel]=static_cast<std::uint8_t>((unsigned(colors[i][channel])*colors[i][3]+127)/255);
    }
    for (unsigned i=0;i<count;++i) pixels[i]=colors[source.indices[i]];
    return true;
}

} // namespace at1::hse_source
