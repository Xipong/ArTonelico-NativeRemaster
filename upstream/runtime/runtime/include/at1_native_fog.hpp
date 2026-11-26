#pragma once

#include "ps2/fpu.hpp"
#include "ps2/memory.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <optional>

namespace ps2::at1_native_fog {
using Color = std::array<std::uint8_t,4>;

// The source's color callbacks operate on RGB and preserve the fourth byte
// (fog intensity in the Qmap writer). Resolve one color without calling guest
// code, writing its stack, or changing its CPU/FPU state. The source transform
// authenticates these bodies together with the Qmap producer.
inline std::optional<Color> shade(std::uint32_t callback, Color color,
                                  std::uint32_t gp = 0xa7ea70u) noexcept {
    switch (callback) {
    case 0: return color;
    case 0x135644: case 0x13578c: case 0x13584c: case 0x1358a8:
    case 0x135958: case 0x1359f4: case 0x135ac0: case 0x135b4c: break;
    // The ninth retail callback (135BDC) uses the source software-double
    // gamma routine. An unproved host pow approximation is not a color owner.
    default: return {};
    }
    if (color == Color{}) return color;
    const auto read = [](unsigned at) { return load<std::uint32_t>(PS2_RAM+at); };
    const int r = color[0], g = color[1], b = color[2];
    const int luminance = 10*r + 19*g + 3*b;
    switch (callback) {
    case 0x135644: {
        if (gp < 31184u || gp-31184u > kRamSize-7u) return {};
        const auto *palette = PS2_RAM + gp-31184u;
        for (unsigned i=0; i<3; ++i) {
            const int low = palette[i], high = palette[4+i];
            color[i] = static_cast<std::uint8_t>(luminance < 444 ?
                low*luminance/444 : low + ((high-low)*(luminance-444) >> 13));
        }
        break;
    }
    case 0x13578c: {
        const int target = (luminance*96 >> 13)+96;
        const int lift = target-std::max({r,g,b});
        if (lift > 0)
            for (unsigned i=0; i<3; ++i) color[i] = static_cast<std::uint8_t>(color[i]+lift);
        break;
    }
    case 0x13584c:
        for (unsigned i=0; i<3; ++i) color[i] = static_cast<std::uint8_t>(255-color[i]);
        break;
    case 0x1358a8: {
        std::array<std::int32_t,3> scaled{};
        for (unsigned i=0; i<3; ++i) {
            // MULT keeps the low signed word before SRA; the source only
            // clamps the upper endpoint, including for unusual signed gains.
            const auto product = std::uint32_t(color[i])*read(0x58ebacu+4*i);
            scaled[i] = std::min(std::bit_cast<std::int32_t>(product) >> 7, 255);
        }
        if (scaled == std::array<std::int32_t,3>{}) scaled[2] = 1;
        for (unsigned i=0; i<3; ++i) color[i] = static_cast<std::uint8_t>(scaled[i]);
        break;
    }
    case 0x135958:
        for (unsigned i=0; i<3; ++i)
            color[i] = static_cast<std::uint8_t>(std::min(int(color[i])+31,255)&192);
        if (!(color[0] || color[1] || color[2])) color[2] = 1;
        break;
    case 0x1359f4:
        for (unsigned i=0; i<3; ++i) color[i] = color[i] >= 128 ? 255 : 0;
        if (!(color[0] || color[1] || color[2])) {
            // Source ties prefer blue, then green; do not replace with an
            // argmax whose tie order changes dark, equally weighted colors.
            const unsigned channel = r>g && r>b ? 0 : g>b ? 1 : 2;
            color[channel] = 255;
        }
        break;
    case 0x135ac0:
        color[0] = color[1] = color[2] = static_cast<std::uint8_t>(
            (std::min({r,g,b})+std::max({r,g,b}))/2);
        break;
    case 0x135b4c: {
        std::uint32_t flags = 0;
        auto value = fp::ee::mul(flags,fp::cvt_s_w(r),read(0xa770a8u));
        value = fp::ee::madd(flags,value,fp::cvt_s_w(g),read(0xa770acu));
        value = fp::ee::madd(flags,value,fp::cvt_s_w(b),read(0xa770b0u));
        color[0] = color[1] = color[2] = static_cast<std::uint8_t>(fp::cvt_w_s(value));
        break;
    }
    }
    return color;
}
} // namespace ps2::at1_native_fog
