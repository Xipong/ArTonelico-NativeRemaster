#pragma once
// Native DDS image codec. No filesystem, resource identity, VRAM or renderer.
#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>

namespace at1::dds {
namespace detail {
inline void require(bool yes,const char *what) {if(!yes)throw std::runtime_error(what);}
inline std::uint32_t u32(std::span<const std::uint8_t> b, std::size_t p) {
    require(p + 4 <= b.size(), "truncated DDS");
    return b[p] | (std::uint32_t(b[p+1])<<8) | (std::uint32_t(b[p+2])<<16) | (std::uint32_t(b[p+3])<<24);
}
inline std::uint32_t rgb565(std::uint32_t v) {
    const auto r = (v>>11)&31u, g=(v>>5)&63u, b=v&31u;
    return ((r<<3)|(r>>2)) | (((g<<2)|(g>>4))<<8) | (((b<<3)|(b>>2))<<16);
}
inline std::uint32_t mix_rgb(std::uint32_t a, std::uint32_t b, unsigned wa, unsigned wb, unsigned d) {
    std::uint32_t c = 0;
    for (unsigned k=0;k<24;k+=8) c |= ((((a>>k)&255u)*wa+((b>>k)&255u)*wb)/d)<<k;
    return c;
}
}
struct Layout {
    std::uint32_t width=0, height=0, format=0;
    std::size_t offset=128, bytes=0;
};
struct Format {
    const char *name;
    std::uint32_t fourcc, dxgi, block_extent, block_bytes, red_mask, blue_mask;
};
// Index is the existing native CPU/GPU format ID. One descriptor owns header
// admission, mip sizing and diagnostics; decoding keeps its inline arithmetic.
inline constexpr std::array<Format,6> format_dispatch{{
    {"unsupported",0,0,0,0,0,0},
    {"BC1",0x31545844,71,4,8,0,0},
    {"BC2",0x33545844,74,4,16,0,0},
    {"BC3",0x35545844,77,4,16,0,0},
    {"RGBA8",0,28,1,4,0xff,0xff0000},
    {"BGRA8",0,87,1,4,0xff0000,0xff},
}};
[[nodiscard]] inline constexpr const Format &format_info(std::uint32_t format) noexcept {
    return format_dispatch[format<format_dispatch.size() ? format : 0];
}
// Both memory and file consumers admit the exact same envelope, including the
// declared mip chain. Only the base level is consumed by the current renderer.
inline Layout inspect(std::span<const std::uint8_t> b,std::size_t file_bytes) {
    detail::require(b.size()>=128 && detail::u32(b,0)==0x20534444 && detail::u32(b,4)==124 && detail::u32(b,76)==32,"invalid DDS header");
    const auto flags=detail::u32(b,8), h=detail::u32(b,12), w=detail::u32(b,16), mips=detail::u32(b,28);
    // DDS_HEADER documents legacy writers omitting CAPS/PIXELFORMAT/MIPMAPCOUNT
    // flags and surface caps. Admit their explicit format/count plus exact
    // extent; these advisory hints do not make valid replacement art corrupt.
    // https://learn.microsoft.com/en-us/windows/win32/direct3ddds/dds-header
    detail::require((flags&6)==6 && w && h && w<=8192 && h<=8192,"DDS dimensions/flags");
    // Legacy writers may add DDPF_ALPHAPIXELS to DDPF_FOURCC. It is an
    // alpha-presence hint, not a different encoding or premultiplication mode;
    // the BC payload still supplies the exact (raw GS) alpha. Reject other flags.
    detail::require(!(flags&0x800000) && detail::u32(b,24)<=1 && detail::u32(b,112)==0,"DDS must be single 2D");
    const bool compressed_flags=(detail::u32(b,80)&~1u)==4;
    detail::require((!(flags&0x20000) || mips) && mips<=unsigned(std::bit_width(std::max(w,h))),"DDS mip count");
    Layout layout; layout.width=w; layout.height=h;
    const auto fourcc=detail::u32(b,84);
    const auto select=[&](auto matches) {
        for (std::uint32_t id=1; id<format_dispatch.size(); ++id)
            if (matches(format_dispatch[id])) return id;
        return 0u;
    };
    if (compressed_flags && fourcc==0x30315844) {
        detail::require(b.size()>=148 && detail::u32(b,132)==3 && detail::u32(b,136)==0 && detail::u32(b,140)==1 && detail::u32(b,144)<=1,"unsupported DX10 shape/alpha");
        const auto fmt=detail::u32(b,128);
        // Explicit sRGB/premultiplied/typeless input is not silently converted.
        layout.format=select([&](const Format &f){return f.dxgi==fmt;});
        layout.offset=148;
    } else if (compressed_flags) {
        layout.format=select([&](const Format &f){return f.fourcc && f.fourcc==fourcc;});
    } else if (detail::u32(b,80)==0x41 && fourcc==0 && detail::u32(b,88)==32 &&
             detail::u32(b,96)==0xff00 && detail::u32(b,104)==0xff000000) {
        const auto red=detail::u32(b,92), blue=detail::u32(b,100);
        layout.format=select([&](const Format &f){return f.block_extent==1 && f.red_mask==red && f.blue_mask==blue;});
    }
    detail::require(layout.format!=0,"unsupported DDS compression/color space");
    const auto &format=format_info(layout.format);
    const bool raw=format.block_extent==1;
    // Only tightly packed, explicit 32-bit RGBA/BGRA UNORM. Do not guess row
    // padding, implicit alpha, typeless or sRGB interpretation.
    detail::require(!raw || ((flags&8) && !(flags&0x80000) && detail::u32(b,20)==w*4),"DDS raw row pitch");
    std::size_t total=layout.offset;
    std::uint32_t mw=w,mh=h;
    for (std::uint32_t i=0;i<std::max(1u,mips);++i) {
        const auto block=format.block_extent;
        const auto n=std::size_t((mw+block-1)/block)*((mh+block-1)/block)*format.block_bytes;
        if (!i) layout.bytes=n;
        detail::require(i==0 || mw>1 || mh>1 || i+1==mips,"excess mip levels");
        total+=n; mw=std::max(1u,mw>>1); mh=std::max(1u,mh>>1);
    }
    detail::require(total==file_bytes && (!(flags&0x80000) || detail::u32(b,20)==layout.bytes),"DDS payload size");
    return layout;
}
// A header-only caller needs 128 bytes, or 148 for the DX10 extension. The
// complete opened extent still goes to inspect; all declared mip bytes count.
inline std::size_t header_size(std::span<const std::uint8_t> header) {
    detail::require(header.size()>=128,"invalid DDS header");
    return detail::u32(header,84)==0x30315844?148u:128u;
}
// Borrowed base level. Format values retain the native GPU contract:
// 1=BC1, 2=BC2, 3=BC3, 4=RGBA8, 5=BGRA8. UNORM with raw alpha;
// no color-space or premultiplication conversion. Words are little endian.
struct View {
    std::uint32_t width{},height{},format{};
    std::span<const std::uint32_t> blocks;
};
inline std::uint32_t decode_texel(const View &im, std::uint32_t x, std::uint32_t y) {
    detail::require(x<im.width && y<im.height && im.format>=1 && im.format<=5,"DDS texel bounds");
    if (im.format>=4) {
        const auto offset=std::uint64_t(y)*im.width+x;
        detail::require(offset<im.blocks.size(),"DDS pixel bounds");
        const auto v=im.blocks[static_cast<std::size_t>(offset)];
        return im.format==4 ? v : (v&0xff00ff00u)|((v&255u)<<16)|((v>>16)&255u);
    }
    const auto words=im.format==1 ? 2u : 4u, p=(y&3u)*4+(x&3u);
    // Native callers may construct a View without inspect()'s DDS dimension
    // cap. Widen before rounding/multiplication and only narrow after admission.
    const auto row_blocks=(std::uint64_t(im.width)+3)/4;
    const auto offset=(std::uint64_t(y/4)*row_blocks+x/4)*words;
    detail::require(offset<=im.blocks.size() && words<=im.blocks.size()-offset,"DDS block bounds");
    const auto at=static_cast<std::size_t>(offset), c=at+(im.format==1?0u:2u);
    const auto a=im.blocks[c]&65535, b=im.blocks[c]>>16, n=(im.blocks[c+1]>>(p*2))&3u;
    const auto ca=detail::rgb565(a), cb=detail::rgb565(b);
    std::uint32_t rgb=n==0?ca:n==1?cb:0, alpha=255;
    if (im.format==1 && a<=b) {
        if (n==2) rgb=detail::mix_rgb(ca,cb,1,1,2);
        if (n==3) alpha=0;
    } else if (n>=2) rgb=detail::mix_rgb(ca,cb,n==2?2:1,n==2?1:2,3);
    if (im.format==2) alpha=((im.blocks[at+p/8]>>((p%8)*4))&15u)*17u;
    if (im.format==3) {
        const auto a0=im.blocks[at]&255u,a1=(im.blocks[at]>>8)&255u;
        const std::uint64_t indices=(std::uint64_t(im.blocks[at+1])<<16)|(im.blocks[at]>>16);
        const auto ai=unsigned((indices>>(p*3))&7);
        alpha=ai==0?a0:ai==1?a1:0;
        if (ai>=2) alpha=a0>a1?((8-ai)*a0+(ai-1)*a1)/7:ai<6?((6-ai)*a0+(ai-1)*a1)/5:ai==6?0:255;
    }
    return rgb|(alpha<<24); // raw pack alpha, NOT 255->128 normalization
}
}
