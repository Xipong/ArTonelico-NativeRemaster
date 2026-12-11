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
namespace detail {
inline std::uint32_t rgba(std::uint32_t word, std::uint32_t format) {
    return format == 4 ? word : (word & 0xff00ff00u) | ((word & 255u) << 16) | ((word >> 16) & 255u);
}

struct Endpoints {
    std::uint32_t first, second;
    bool transparent;

    Endpoints(std::uint32_t word, bool bc1)
        : first(rgb565(word & 65535u)), second(rgb565(word >> 16)),
          transparent(bc1 && (word & 65535u) <= (word >> 16)) {}

    std::uint32_t color(unsigned selector) const {
        constexpr std::uint32_t opaque = 0xff000000u;
        switch (selector) {
        case 0: return first | opaque;
        case 1: return second | opaque;
        case 2: return opaque | (transparent ? mix_rgb(first, second, 1, 1, 2) : mix_rgb(first, second, 2, 1, 3));
        default: return transparent ? 0 : opaque | mix_rgb(first, second, 1, 2, 3);
        }
    }
};

inline unsigned bc3_alpha(unsigned a, unsigned b, unsigned i) {
    if (i == 0) return a;
    if (i == 1) return b;
    if (a > b) return ((8 - i) * a + (i - 1) * b) / 7;
    if (i < 6) return ((6 - i) * a + (i - 1) * b) / 5;
    return i == 6 ? 0 : 255;
}

// Sixteen adjacent three-bit selectors agree iff the first fifteen
// equal the last fifteen. Endpoints occupy the low sixteen bits.
inline bool uniform_bc3_selector(std::uint64_t bits) {
    return (bits>>19)==((bits>>16)&((1ull<<45)-1));
}

inline std::uint64_t alpha_word(const std::uint32_t* block) {
    return std::uint64_t(block[1]) << 32 | block[0];
}
} // namespace detail

inline std::uint32_t decode_texel(const View &im, std::uint32_t x, std::uint32_t y) {
    detail::require(x<im.width && y<im.height && im.format>=1 && im.format<=5,"DDS texel bounds");
    if (im.format>=4) {
        const auto offset=std::uint64_t(y)*im.width+x;
        detail::require(offset<im.blocks.size(),"DDS pixel bounds");
        return detail::rgba(im.blocks[static_cast<std::size_t>(offset)], im.format);
    }
    const auto words=im.format==1 ? 2u : 4u, p=(y&3u)*4+(x&3u);
    // Native callers may construct a View without inspect()'s DDS dimension
    // cap. Widen before rounding/multiplication and only narrow after admission.
    const auto row_blocks=(std::uint64_t(im.width)+3)/4;
    const auto offset=(std::uint64_t(y/4)*row_blocks+x/4)*words;
    detail::require(offset<=im.blocks.size() && words<=im.blocks.size()-offset,"DDS block bounds");
    const auto at=static_cast<std::size_t>(offset), c=at+(im.format==1?0u:2u);
    const detail::Endpoints endpoints(im.blocks[c], im.format == 1);
    const auto color = endpoints.color((im.blocks[c + 1] >> (p * 2)) & 3u);
    if (im.format == 1) return color;
    const auto block = im.blocks.data() + at;
    unsigned alpha;
    if (im.format == 2) alpha = ((block[p / 8] >> (p % 8 * 4)) & 15u) * 17;
    else alpha = detail::bc3_alpha(block[0] & 255u, (block[0] >> 8) & 255u,
                                   (detail::alpha_word(block) >> (16 + p * 3)) & 7u);
    return (color & 0xffffffu) | (alpha << 24);
}

// A culled material can still need a coverage proof. Read only the alpha
// selectors for the logical extent, ignoring padding at the right/bottom.
inline std::array<unsigned,2> block_alpha_bounds(const View &image) {
    const unsigned words=image.format==1 ? 2 : 4;
    const auto columns=(std::uint64_t(image.width)+3)/4;
    const auto rows=(std::uint64_t(image.height)+3)/4;
    detail::require(image.format>=1 && image.format<=3 && columns && rows &&
                    rows*columns*words<=image.blocks.size(),"DDS block bounds");
    unsigned lo=255,hi=0;
    const auto observe=[&](unsigned alpha) {
        lo=std::min(lo,alpha);
        hi=std::max(hi,alpha);
    };
    for (unsigned y=0;y<rows;++y) for (unsigned x=0;x<columns;++x) {
        if (lo==0 && hi==255) return {lo,hi};
        const auto *block=image.blocks.data()+(y*columns+x)*words;
        const auto bits=detail::alpha_word(block);
        const auto a=block[0]&255u,b=(block[0]>>8)&255u;
        if (image.format==3 && detail::uniform_bc3_selector(bits)) {
            observe(detail::bc3_alpha(a,b,(bits>>16)&7u));
            continue;
        }
        if (image.format==1 && (block[0]&65535u)>(block[0]>>16)) {
            observe(255);
            continue;
        }
        const unsigned width=std::min(4u,image.width-4*x);
        const unsigned height=std::min(4u,image.height-4*y);
        for (unsigned row=0;row<height;++row) for (unsigned col=0;col<width;++col) {
            const unsigned p=row*4+col;
            if (image.format==1) observe(((block[1]>>(2*p))&3u)==3 ? 0 : 255);
            else if (image.format==2) observe(((bits>>(4*p))&15u)*17);
            else observe(detail::bc3_alpha(a,b,(bits>>(16+3*p))&7u));
        }
    }
    return {lo,hi};
}

namespace detail {
template<unsigned Format>
void decode_blocks(const View& image, unsigned x, unsigned y, unsigned width, unsigned height,
                   std::span<std::uint32_t> output) {
    constexpr unsigned words = Format == 1 ? 2 : 4;
    const auto stride = ((std::uint64_t(image.width) + 3) / 4) * words;
    const auto right = x + width, bottom = y + height;
    const auto end = ((bottom - 1) / 4) * stride + std::uint64_t((right - 1) / 4 + 1) * words;
    require(end <= image.blocks.size(), "DDS block bounds");
    for (unsigned by = y / 4; by <= (bottom - 1) / 4; ++by) {
        const auto first_y = std::max(y, by * 4) - by * 4;
        const auto end_y = std::min(4u, bottom - by * 4);
        for (unsigned bx = x / 4; bx <= (right - 1) / 4; ++bx) {
            const auto* block = image.blocks.data() + by * stride + std::uint64_t(bx) * words;
            const auto* rgb = block + words - 2;
            const auto selectors = rgb[1];
            const auto alpha_bits = Format == 1 ? 0u : alpha_word(block);
            const Endpoints endpoints(rgb[0], Format == 1);
            std::uint32_t colors[4];
            for (unsigned i = 0; i < 4; ++i)
                colors[i] = endpoints.color(i) & (Format == 1 ? 0xffffffffu : 0xffffffu);
            std::uint32_t alphas[8];
            if constexpr (Format == 3) {
                const auto a=block[0]&255u,b=(block[0]>>8)&255u;
                if (uniform_bc3_selector(alpha_bits))
                    std::fill_n(alphas,8,bc3_alpha(a,b,(alpha_bits>>16)&7u)<<24);
                else for (unsigned i=0;i<8;++i) alphas[i]=bc3_alpha(a,b,i)<<24;
            }
            const auto first_x = std::max(x, bx * 4) - bx * 4;
            const auto end_x = std::min(4u, right - bx * 4);
            for (unsigned row = first_y; row < end_y; ++row) {
                auto* dest = output.data() + std::size_t(by * 4 + row - y) * width + (bx * 4 + first_x - x);
                for (unsigned col = first_x; col < end_x; ++col) {
                    const unsigned p = row * 4 + col;
                    auto value = colors[(selectors >> (p * 2)) & 3u];
                    if constexpr (Format == 2)
                        value |= ((alpha_bits >> (p * 4)) & 15u) * 0x11000000u;
                    if constexpr (Format == 3)
                        value |= alphas[(alpha_bits >> (16 + p * 3)) & 7u];
                    *dest++ = value;
                }
            }
        }
    }
}
} // namespace detail

// Decode precisely the requested crop into tightly packed output rows.
inline void decode_region(const View& image, unsigned x, unsigned y, unsigned width, unsigned height,
                          std::span<std::uint32_t> output) {
    if (width == 1 && height == 1 && output.size() == 1) {
        output.front() = decode_texel(image, x, y);
        return;
    }
    detail::require(x <= image.width && y <= image.height && width <= image.width - x &&
                    height <= image.height - y && image.format >= 1 && image.format <= 5 &&
                    std::uint64_t(width) * height == output.size(), "DDS region bounds");
    if (!width || !height) return;
    switch (image.format) {
    case 1: return detail::decode_blocks<1>(image, x, y, width, height, output);
    case 2: return detail::decode_blocks<2>(image, x, y, width, height, output);
    case 3: return detail::decode_blocks<3>(image, x, y, width, height, output);
    }
    const auto end = std::uint64_t(y + height - 1) * image.width + x + width;
    detail::require(end <= image.blocks.size(), "DDS pixel bounds");
    for (unsigned row = 0; row < height; ++row) {
        const auto* src = image.blocks.data() + std::size_t(y + row) * image.width + x;
        auto* dest = output.data() + std::size_t(row) * width;
        if (image.format == 4) std::copy_n(src, width, dest);
        else std::transform(src, src + width, dest, [](auto pixel) { return detail::rgba(pixel, 5); });
    }
}
}
