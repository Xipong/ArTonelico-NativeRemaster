#pragma once

#include <array>
#include <charconv>
#include <cstdint>
#include <optional>
#include <span>

namespace at1::inventory_quantity {
inline constexpr std::uint32_t glyph_table = 0x40ce90;
inline constexpr unsigned max_digits = 6, glyph_record_bytes = 20;

constexpr bool primary_descriptor(std::uint32_t descriptor) noexcept {
    constexpr auto row = [](std::uint32_t d, std::uint32_t first, unsigned stride) {
        return d >= first && (d-first)%stride == 0 && (d-first)/stride < 10;
    };
    return row(descriptor,0x420900,4*48) || row(descriptor,0x41f1c0,5*48);
}

struct Digit {
    std::uint32_t uv0{}, xyz0{}, uv1{}, xyz1{};
};
struct Run {
    std::uint64_t tex0{}, rgbaq{};
    unsigned count{};
    std::array<Digit,max_digits> digits{};
};

// The verified 119a94 leaf writes a shared state tag then one UV/XYZ group
// per character, not one caption packet per glyph. Pass only the final
// immutable run from the checked 118240 type-20 owner. This does not retire
// GS state or prove the live TEX0/CLUT binding by itself.
inline std::optional<Run> decode(std::uint32_t descriptor,
    std::span<const std::uint8_t> widget, std::span<const std::uint8_t> glyphs,
    std::span<const std::uint8_t> formatted, std::span<const std::uint8_t> packet) {
    const auto read = [](std::span<const std::uint8_t> bytes, unsigned at, unsigned count) {
        std::uint64_t result{};
        for (unsigned i=0;i<count;++i) result|=std::uint64_t(bytes[at+i])<<(i*8);
        return result;
    };
    if (!primary_descriptor(descriptor) || widget.size()!=48 ||
        read(widget,0,4)!=glyph_table || read(widget,12,4)!=20 ||
        glyphs.size()!=10*glyph_record_bytes) return {};
    const auto value=read(widget,16,4);
    if (value>999999) return {};
    std::array<char,max_digits> decimal{};
    const auto [end,error]=std::to_chars(decimal.data(),decimal.data()+decimal.size(),value);
    if (error!=std::errc{}) return {};
    const unsigned n=unsigned(end-decimal.data());
    if (formatted.size()!=n+1 || formatted[n] || packet.size()!=64+32*n ||
        read(packet,0,8)!=0x3400000000008001ull || read(packet,8,8)!=0xf160 ||
        read(packet,16,8)!=0x156 || read(packet,48,8)!=(0x4400000000008000ull|n) ||
        read(packet,56,8)!=0x5353) return {};
    Run run{read(packet,24,8),read(packet,32,8),n};
    for(unsigned i=0;i<n;++i) {
        if (formatted[i]!=std::uint8_t(decimal[i])) return {};
        const unsigned cell=unsigned(decimal[i]-'0')*glyph_record_bytes;
        if (read(glyphs,cell,2)!=8) return {};
        const auto uv = [&](unsigned offset,unsigned center) {
            const auto a=read(glyphs,cell+offset,2),b=read(glyphs,cell+offset+2,2);
            return ((b*16+center)<<16)|(a*16+center);
        };
        const unsigned at=64+32*i;
        const auto u0=read(packet,at,8),x0=read(packet,at+8,8);
        const auto u1=read(packet,at+16,8),x1=read(packet,at+24,8);
        if(u0!=uv(2,8) || u1!=uv(6,24) || (x0>>32) || (x1>>32) ||
           (x1&65535)<=(x0&65535) || (x1>>16)<=(x0>>16)) return {};
        run.digits[i]={std::uint32_t(u0),std::uint32_t(x0),std::uint32_t(u1),std::uint32_t(x1)};
    }
    return run;
}
}
