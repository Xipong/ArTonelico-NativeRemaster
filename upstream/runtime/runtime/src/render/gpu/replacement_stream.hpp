#pragma once

// Serializer for the existing external DDS filename hash schema. The caller
// supplies immutable logical image samples and encodes local 256-byte blocks.
// This format codec has no renderer memory, page addressing or GPU readback.
// Contract: GSTextureCache.cpp HashTextureLevel/Create and SourceRegion::Create
// in the pinned source documented in docs/content/textures/hd-textures.md.
#include <array>
#include <cstddef>
#include <cstdint>

namespace ps2::renderer::gpu::replacement {

struct Region {
    // A zero extent means the full TEX0 axis, not an empty image. Origin is
    // meaningful only for a nonzero extent. Derive it from CURRENT CLAMP, never
    // from the old -r<hex64> filename's historical origin.
    std::uint32_t x = 0, y = 0, width = 0, height = 0;
};

inline Region source_region(std::uint64_t tex0, std::uint64_t clamp) {
    Region r;
    const auto axis = [](std::uint32_t mode, std::uint32_t mn, std::uint32_t mx,
                         std::uint32_t size, std::uint32_t &origin, std::uint32_t &extent) {
        if (mode == 2 && mx >= mn) {
            const std::uint32_t n = mx - mn + 1;
            if (n < size || mx >= size) origin = mn, extent = n;
        } else if (mode == 3 && mn != 0) {
            const std::uint32_t n = ((mn | mx) - mx) + 1;
            if (n < size || (mx != 0 && n <= size)) origin = mx, extent = n;
        }
    };
    axis(static_cast<std::uint32_t>(clamp & 3), static_cast<std::uint32_t>((clamp >> 4) & 1023),
         static_cast<std::uint32_t>((clamp >> 14) & 1023), 1u << ((tex0 >> 26) & 15), r.x, r.width);
    axis(static_cast<std::uint32_t>((clamp >> 2) & 3), static_cast<std::uint32_t>((clamp >> 24) & 1023),
         static_cast<std::uint32_t>((clamp >> 34) & 1023), 1u << ((tex0 >> 30) & 15), r.y, r.height);
    return r;
}

inline std::uint32_t palette_entries(std::uint32_t psm) {
    switch (psm) {
    case 0x13: case 0x1b: return 256;
    case 0x14: case 0x24: case 0x2c: return 16;
    default: return 0;
    }
}

// Full replacement keys serialize native 256-byte blocks. Compute the
// sample positions at compile time, leaving no format dispatch or bounds
// checks inside the pixel loop. Width and height may include a final block.
template<unsigned Format, class Image, class Update>
bool stream_blocks(const Image &image, unsigned width, unsigned height, Update update) {
    constexpr unsigned bw=Format==0 ? 8 : Format==0x13 ? 16 : 32;
    constexpr unsigned bh=Format==0 ? 8 : 16;
    if (image.width<((width+bw-1)&~(bw-1)) || image.height<((height+bh-1)&~(bh-1)))
        return false;
    struct Slot { std::uint8_t word, shift; };
    static constexpr auto slots=[] {
        std::array<Slot,bw*bh> result{};
        constexpr unsigned column[2][8]={{0,1,4,5,8,9,12,13},{2,3,6,7,10,11,14,15}};
        for (unsigned y=0;y<bh;++y) for (unsigned x=0;x<bw;++x) {
            const unsigned lane=column[y&1][x&7u];
            const unsigned phase=(((y>>1)^(y>>2))&1u)*8;
            const auto word=Format==0 ? y/2*16+lane : y/4*16+(lane^phase);
            const auto shift=Format==0 ? 0u : Format==0x13 ? (x>>3)*16+(y&2u)*4 : (x&24u)+(y&2u)*2;
            result[y*bw+x]={std::uint8_t(word),std::uint8_t(shift)};
        }
        return result;
    }();
    const auto &pixels=*image.pixels;
    for (unsigned y=0;y<height;y+=bh) for (unsigned x=0;x<width;x+=bw) {
        std::array<std::uint32_t,64> words{};
        for (unsigned row=0;row<bh;++row) {
            const auto start=std::size_t(y+row)*image.width+x;
            for (unsigned col=0;col<bw;++col) {
                const auto [word,shift]=slots[row*bw+col];
                const auto i=start+col;
                if constexpr (Format==0) words[word]=pixels.samples[i];
                else if constexpr (Format==0x13) words[word]|=std::uint32_t(pixels.packed[i])<<shift;
                else words[word]|=std::uint32_t((pixels.packed[i/2]>>(4*(i&1)))&15u)<<shift;
            }
        }
        update(words.data(),sizeof(words));
    }
    return true;
}

// The caller has validated the complete image and TEX0. A Y-only region
// at zero still hashes whole blocks. X regions and masked lanes never do.
template<class Image, class Update>
bool stream_level(const Image &image, unsigned width, unsigned height, Region region, Update update) {
    if (!region.width && !region.y) {
        if (image.format==0 && width>=8 && height>=8)
            return stream_blocks<0>(image,width,height,update);
        if (image.format==0x13 && width>=16 && height>=16)
            return stream_blocks<0x13>(image,width,height,update);
        if (image.format==0x14 && width>=32 && height>=16)
            return stream_blocks<0x14>(image,width,height,update);
    }
    if (region.y+height>image.height) return false;
    const auto bytes=image.source_bytes();
    if (image.format==0 || palette_entries(image.format)==256) {
        // The CT32 filename schema adds the sub-block X offset in bytes.
        const auto scale=image.format==0 ? 4u : 1u;
        const auto offset=(region.x&~7u)*scale+(region.x&7u);
        const auto stride=std::size_t(image.width)*scale;
        if (offset+width*scale>stride) return false;
        for (unsigned y=region.y;y<region.y+height;++y)
            update(bytes.data()+y*stride+offset,width*scale);
    } else {
        // Small and cropped T4 images use one byte per index.
        if (region.x+width>image.width) return false;
        std::array<std::uint8_t,1024> row;
        for (unsigned y=region.y;y<region.y+height;++y) {
            auto i=std::size_t(y)*image.width+region.x;
            for (unsigned x=0;x<width;++x,++i) row[x]=(bytes[i/2]>>(4*(i&1)))&15u;
            update(row.data(),width);
        }
    }
    return true;
}

} // namespace ps2::renderer::gpu::replacement
