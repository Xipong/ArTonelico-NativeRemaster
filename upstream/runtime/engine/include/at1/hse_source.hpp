#pragma once

#include <algorithm>
#include <array>
#include <memory>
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
    bool operator==(const Part &) const=default;
};

inline Part decode_part(std::span<const std::uint8_t,28> bytes,unsigned position) {
    const auto u16=[&](unsigned at) { return std::uint16_t(bytes[at]|unsigned(bytes[at+1])<<8); };
    const auto s16=[&](unsigned at) { return static_cast<std::int16_t>(u16(at)); };
    const auto u32=[&](unsigned at) { return std::uint32_t(u16(at))|(std::uint32_t(u16(at+2))<<16); };
    const auto form=u32(8),flags=u32(20);
    const auto square=static_cast<std::uint16_t>((form>>28)*8);
    return {position,flags,form,0,u16(0),u16(2),square?square:u16(12),square?square:u16(14),
            u16(16),s16(4),s16(6),s16(24),s16(26)};
}

struct Pose {
    unsigned cel_count{}, group{}, duration{};
    std::int16_t x{}, y{};
    std::vector<Part> parts;
};

struct AnimationLayout {
    unsigned cels{}, groups{}, counts_at{}, parts_at{};

    std::optional<unsigned> size(std::span<const std::uint8_t> counts) const {
        if (counts.size() != groups) return {};
        unsigned parts = 0;
        for (auto count : counts) {
            if (count > 127) return {};
            parts += count;
        }
        return parts_at + 28 * parts;
    }
};

inline std::optional<AnimationLayout> layout(std::span<const std::uint8_t> src) {
    if (src.size()<12 || src.size()>(1u<<20) || src[0]!='H' || src[1]!='S' || src[2]!='E') return {};
    const unsigned cels=src[3], groups=src[4], commands=unsigned(src[8])|(unsigned(src[9])<<8);
    if (!cels || cels>commands || !groups || groups>127 || commands>128) return {};
    const auto aligned=[](unsigned n) { return (n+3)&~3u; };
    const unsigned counts_at=12+aligned(commands*10);
    return AnimationLayout{cels, groups, counts_at, counts_at+aligned(groups)};
}

// Import all cels and part groups in source order. The part image is a slot
// until a particular actor chooses its image table.
class Animation {
public:
    struct Group {
        unsigned offset{};
        std::vector<Part> parts;
    };

    static std::optional<Animation> decode(std::span<const std::uint8_t> src) {
        const auto shape=layout(src);
        if (!shape || shape->parts_at>src.size()) return {};
        const auto counts=src.subspan(shape->counts_at,shape->groups);
        if (shape->size(counts)!=src.size()) return {};
        const auto u16=[&](unsigned i) {
            return std::uint16_t(unsigned(src[i])|(unsigned(src[i+1])<<8));
        };
        const auto s16=[&](unsigned i) { return static_cast<std::int16_t>(u16(i)); };

        Animation out;
        out.cels_.reserve(shape->cels);
        for (unsigned cel=0;cel<shape->cels;++cel) {
            const unsigned cmd=12+10*cel;
            out.cels_.push_back({u16(cmd),u16(cmd+2),s16(cmd+6),s16(cmd+8)});
        }
        out.groups_.reserve(shape->groups);
        unsigned at=shape->parts_at;
        for (auto count:counts) {
            auto &group=out.groups_.emplace_back(Group{at,{}});
            group.parts.reserve(count);
            for (unsigned i=0;i<count;++i,at+=28)
                group.parts.push_back(decode_part(std::span<const std::uint8_t,28>(src.data()+at,28),at));
        }
        return out;
    }

    unsigned cel_count() const { return static_cast<unsigned>(cels_.size()); }
    const std::vector<Group> &groups() const { return groups_; }

    std::optional<Pose> select(unsigned ordinal, std::span<const std::int16_t> image_slots) const {
        if (ordinal>=cels_.size()) return {};
        const auto &cel=cels_[ordinal];
        if (cel.group>=groups_.size()) return {};
        const auto &source=groups_[cel.group].parts;
        Pose result{cel_count(),cel.group,cel.duration,cel.x,cel.y,{}};
        result.parts.reserve(source.size());
        for (auto part:source) {
            const unsigned slot=(part.flags>>14)&31;
            if (slot>=image_slots.size() || image_slots[slot]<0) return {};
            part.image=static_cast<std::uint16_t>(image_slots[slot]);
            result.parts.push_back(part);
        }
        return result;
    }

private:
    struct Cel {
        std::uint16_t group{}, duration{};
        std::int16_t x{}, y{};
    };
    std::vector<Cel> cels_;
    std::vector<Group> groups_;
};

inline std::optional<Pose> pose(std::span<const std::uint8_t> src, unsigned cel,
                               std::span<const std::int16_t> image_slots) {
    auto animation=Animation::decode(src);
    return animation ? animation->select(cel,image_slots) : std::nullopt;
}

// Narrow original TIM8 layout used by the HSE source. Preserve palette words
// in image-index order. Any alpha/material interpretation stays with caller.
struct IndexedImage {
    static constexpr unsigned width=256,height=256;
    std::array<std::uint16_t,256> palette{};
    std::vector<std::uint8_t> indices;
};

struct Atlas {
    std::shared_ptr<const IndexedImage> image;
    std::uint64_t generation{};
};

// TIM placement and the shape of the single CLUT are upload instructions.
// Only the palette and indices reach the native sampler. Compare those bytes
// before allocating when the same slot is loaded again.
inline std::shared_ptr<const IndexedImage> tim8(std::span<const std::uint8_t> src,
                                               const std::shared_ptr<const IndexedImage> &current={}) {
    if (src.size()!=66080) return {};
    const auto u16=[&](unsigned at) { return unsigned(src[at])|(unsigned(src[at+1])<<8); };
    constexpr std::array<std::uint8_t,12> header{16,0,0,0,9,0,0,0,12,2,0,0};
    if (!std::ranges::equal(src.first(12),header) || u16(16)*u16(18)!=256 ||
        u16(532)!=12 || u16(534)!=1 || u16(540)!=128 || u16(542)!=256) return {};
    IndexedImage result;
    for (unsigned i=0;i<256;++i) result.palette[i]=static_cast<std::uint16_t>(u16(20+2*i));
    const auto pixels=src.subspan(544);
    if (current && current->palette==result.palette && std::ranges::equal(current->indices,pixels)) return current;
    result.indices.assign(pixels.begin(),pixels.end());
    return std::make_shared<const IndexedImage>(std::move(result));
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
