#pragma once
#include <algorithm>
#include <cstdint>
#include <span>

namespace ps2::renderer::gpu::hw::material_alpha {

// Bounds belong to the immutable decoded image, including every mip level.
// Unknown sources (notably hardware-compressed replacement images) keep the
// complete byte interval. Filtering and addressing cannot introduce a texel
// outside these bounds; the shader rounds filtered samples back to bytes.
struct Range {
    unsigned low{}, high{255};
    bool is(unsigned value) const { return low==value && high==value; }
    void include(Range other) {
        low=std::min(low,other.low);high=std::max(high,other.high);
    }
};

inline Range rgba(std::span<const std::uint32_t> pixels) {
    if(pixels.empty())return {};
    Range result{255,0};
    for(auto pixel:pixels) {
        const auto alpha=pixel>>24;
        result.low=std::min(result.low,alpha);result.high=std::max(result.high,alpha);
    }
    return result;
}

// The instance tint has byte/128 precision, exactly representable in FP32.
// Constant vertex alpha uses the shader's flat-channel interpolation guard.
// Varying alpha deliberately includes a byte of slack at each end for raster
// interpolation and the different truncation guard used by alpha-test draws.
inline Range tint(Range vertices,unsigned value) {
    const auto low=vertices.low*value/128,high=vertices.high*value/128;
    if(vertices.low==vertices.high)return {low,high};
    return {low ? low-1 : 0,high+1};
}

inline Range shade(const std::uint32_t *setup,Range vertices,Range texture) {
    constexpr unsigned textured_rgba=2u|8192u;
    if((setup[0]&textured_rgba)!=textured_rgba)return vertices;
    const auto clamp=[](unsigned value){return std::min(value,255u);};
    switch((setup[7]>>20)&3u) {
    case 0: return {clamp(texture.low*vertices.low/128),clamp(texture.high*vertices.high/128)};
    case 2: return {clamp(texture.low+vertices.low),clamp(texture.high+vertices.high)};
    default:return texture;
    }
}

inline bool always_pass(const std::uint32_t *setup,Range alpha) {
    if(!(setup[0]&64u))return true;
    const auto ref=setup[8]&255u;
    switch(setup[7]&7u) {
    case 0:return false;
    case 1:return true;
    case 2:return alpha.high<ref;
    case 3:return alpha.high<=ref;
    case 4:return alpha.is(ref);
    case 5:return alpha.low>=ref;
    case 6:return alpha.low>ref;
    default:return alpha.high<ref || alpha.low>ref;
    }
}

// ((Cs-Cd)*128 >> 7)+Cd == Cs. A whole-byte attachment mask then
// performs the same ordered write without reading destination color.
// Keep alpha-test/filtering flags intact: the proof removes extra passes,
// never changes texture sampling or the shaded alpha used by the game.
inline bool source_over_is_copy(const std::uint32_t *setup,Range alpha,unsigned &channels) {
    constexpr unsigned excluded=128u|1024u|65536u; // DATE/PABE/dither
    if(!alpha.is(128) || !always_pass(setup,alpha) || !(setup[0]&8u) ||
       (setup[0]&excluded) || setup[3]>1u || ((setup[7]>>12)&255u)!=0x44u)return false;
    channels=0;
    for(unsigned i=0;i<(setup[3] ? 3u : 4u);++i) {
        const auto byte=(setup[4]>>(i*8))&255u;
        if(byte!=0 && byte!=255)return false;
        if(!byte)channels|=1u<<i;
    }
    return true;
}

} // namespace ps2::renderer::gpu::hw::material_alpha
