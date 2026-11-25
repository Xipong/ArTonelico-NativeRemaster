#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace ps2::gs::gpu::hw::scene_feedback_apron {

constexpr unsigned flag = 512u; // native identity-copy setup word 41
constexpr unsigned limit = 8;  // at most four pending rasters and four CLUT loads
using U = std::uint32_t;
using Target = std::array<U,5>;
struct Point {
    float x{}, y{};
    bool operator==(const Point &) const = default;
};
struct Pending {
    std::uint64_t generation{};
    std::size_t setup{}, next_vertex{}, next_op{}, copy_op{};
    Target target{};
    std::array<U,3> at{};
    unsigned matched{};
    bool frozen_copy{};
    U rgba{};
    std::array<U,7> texture{};
    std::array<Point,4> quad{}; // cyclic order (TL, TR, BR, BL) in original texture coordinates
};

inline bool common(const U *s, Target target, U width, U height) noexcept {
    // Point FST, MODULATE/TCC, As source-over, COLCLAMP/AEM, ALWAYS Z.
    // No DATE, alpha test, PABE, FBA, scanmask, dither, fog or color mask.
    return target[2] == 1 && s[0] == 0xaa1au && s[7] == 0x44100u && s[4] == 0 &&
        s[1] == target[0] && s[2] == target[1] && s[3] == target[2] &&
        s[5] == target[3] && s[6] == target[4] && s[24] == ~0u &&
        s[10] == (width - 1) << 16 && s[11] == (height - 1) << 16 &&
        (s[20] & 65535u) == 0x8080u;
}

inline bool copy(const U *s, const U *r, Target target, U width, U height) noexcept {
    return common(s,target,width,height) && r[1] == 1 && r[24] == 0 &&
        r[13] == 0x80808080u; // scene_bank_copy::plan already proved owner and taps
}

inline float cross(Point a, Point b, Point c) noexcept {
    return (b.x-a.x)*(c.y-a.y) - (b.y-a.y)*(c.x-a.x);
}

inline bool accept(Pending &p, const U *s, const U *r, U width, U height, unsigned at) noexcept {
    const U rgba = r[12];
    const U gray = rgba & 255u, alpha = rgba >> 24;
    if (p.matched > 1 || at < p.at[p.matched] || at-p.at[0] > limit ||
        !common(s,p.target,width,height) || r[1] || s[14] != 0x0au || s[15] != (9u | 8u<<8) || s[13] != 8u ||
        r[13] != rgba || r[14] != rgba || (rgba & 0xffffffu) != gray*0x010101u ||
        gray >= 128u || alpha == 0u || alpha > 128u || r[24] ||
        std::bit_cast<float>(r[25]) != 0 || std::bit_cast<float>(r[26]) != 0) return false;
    const std::array<U,7> texture{s[12],s[13],s[25],s[26],s[27],s[28],s[29]};
    if (p.matched && (p.rgba != rgba || p.texture != texture)) return false;
    auto quad = p.quad;
    unsigned mask = 0;
    for (unsigned i=0; i<3; ++i) {
        const float u=std::bit_cast<float>(r[15+3*i]), v=std::bit_cast<float>(r[16+3*i]);
        const Point xy{std::bit_cast<float>(r[4+2*i]),std::bit_cast<float>(r[5+2*i])};
        if ((u != 8 && u != 512*16+8) || (v != 8 && v != 256*16+8) ||
            !std::isfinite(xy.x) || !std::isfinite(xy.y) || std::abs(xy.x)>2048 || std::abs(xy.y)>2048) return false;
        const unsigned corner = v == 8 ? unsigned(u != 8) : u == 8 ? 3 : 2;
        const unsigned bit=1u<<corner;
        if ((mask & bit) || (p.matched && (bit & 0xau) && quad[corner]!=xy)) return false;
        mask |= bit;
        quad[corner] = xy;
    }
    if (mask != (p.matched ? 0xeu : 0xbu)) return false;
    if (p.matched) {
        // Four corners originate from one affine quad, with at most two GS
        // 1/16-cell quantization errors in opposite-corner sums.
        if (std::abs(quad[0].x + quad[2].x - quad[1].x - quad[3].x) > 0.125f ||
            std::abs(quad[0].y + quad[2].y - quad[1].y - quad[3].y) > 0.125f) return false;
        const auto turn = cross(quad[0],quad[1],quad[2]);
        if (!turn) return false;
        for (unsigned i=1;i<4;++i)
            if (turn*cross(quad[i],quad[(i+1)&3u],quad[(i+2)&3u]) <= 0) return false;
        if (turn<0) std::reverse(quad.begin(),quad.end());
    }
    p.quad = quad;
    p.rgba = rgba;
    p.texture = texture;
    p.at[++p.matched] = at;
    return true;
}

} // namespace ps2::gs::gpu::hw::scene_feedback_apron
