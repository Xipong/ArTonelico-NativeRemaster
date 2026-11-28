#pragma once

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <span>

namespace ps2::at1_backdrop {
// Retail direct fan: four PACKED (STQ, RGBA, XYZ2) vertices. GIF ignores its
// reserved bits 16..45; the player uses them to carry the source's side policy
// with this exact fan, including across scratch banks and the render queue.
inline constexpr std::uint64_t fan_tag = 0x3000000000008004ull;
inline constexpr std::uint64_t fan_regs = 0xfffffffffffff512ull;
inline constexpr std::uint64_t extend_left = 0x01543142ull << 16;
inline constexpr unsigned fan_payload = 12;

// Source reflection uses raw 12.4 GS coordinates, before XYOFFSET or
// drawable projection. Both owners must make the same rectangle decision.
inline bool reflect_left(const std::array<unsigned,4> &x,const std::array<unsigned,4> &y,
                         unsigned origin) noexcept {
    const auto edge=x[0],right=x[1];
    return edge<origin && origin-edge<(640u*16u+5u)/6u && right>origin &&
        2u*edge>=right && x[2]==right && x[3]==edge &&
        y[0]==y[1] && y[2]==y[3] && y[0]<y[3];
}

// Ordinary field-quad handoff: only the tag's reserved bits and the high 24
// bits of each PACKED RGBA lane change. Even fragmented/refused PATH3 runs
// therefore retain exactly the original GS writes and raster kicks.
namespace field_motion {
enum class Layer : unsigned { floor, decor, backdrop };
inline constexpr auto flag=0x1bull<<41;
static_assert((flag&(fan_tag|extend_left))==0 && flag<(1ull<<46));
inline constexpr unsigned max_corners=10, corner_bytes=48, tag_bytes=16, words=6;
struct Tag { unsigned record{}; Layer layer{}; std::uint64_t life{}, tex0{}; float scale{}; };

constexpr unsigned rgba_lane(unsigned byte) noexcept {
    return tag_bytes+(byte/12)*corner_bytes+16+(byte%12)/3*4+1+byte%3;
}
inline std::array<std::uint32_t,words> encode(const Tag &id) noexcept {
    return {id.record|(unsigned(id.layer)<<25),std::uint32_t(id.life),std::uint32_t(id.life>>32),
            std::bit_cast<std::uint32_t>(id.scale),std::uint32_t(id.tex0),std::uint32_t(id.tex0>>32)};
}
inline Tag decode(std::span<const std::uint8_t> fan) noexcept {
    if(fan.size()<tag_bytes+3*corner_bytes) return {};
    std::array<std::uint32_t,words> w{};
    for(unsigned i=0;i<words*4;++i) w[i/4]|=std::uint32_t(fan[rgba_lane(i)])<<(8*(i%4));
    Tag id{w[0]&0x1ffffffu,Layer(w[0]>>25),w[1]|(std::uint64_t(w[2])<<32),
           w[4]|(std::uint64_t(w[5])<<32),std::bit_cast<float>(w[3])};
    if(id.record<0x100000u || (id.record&15u) || id.layer>Layer::backdrop || !id.life ||
       !std::isfinite(id.scale) || id.scale<=0.f || id.scale>1.f) return {};
    return id;
}
inline std::uint64_t part(const Tag &id,unsigned triangle) noexcept {
    return (0x464c44ull<<32)|(std::uint64_t(id.layer)<<29)|(std::uint64_t(id.record)<<4)|triangle;
}
} // namespace field_motion
} // namespace ps2::at1_backdrop
