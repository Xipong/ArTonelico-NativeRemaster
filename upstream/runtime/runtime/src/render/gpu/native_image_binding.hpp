#pragma once
#include "native_image_resources.hpp"

namespace ps2::renderer::gpu::hw::native_image {

inline std::pair<unsigned,unsigned> source_texture_extent(const std::uint32_t *s) {
    const auto dimension=[](unsigned exponent,unsigned mode,std::uint32_t region) {
        auto size=1u<<std::min(exponent,11u);
        if(mode>=2u) {
            const auto lo=region&1023u,hi=(region>>16)&1023u;
            size=std::max(size,(mode==3u ? (lo|hi) : std::max(lo,hi))+1u);
        }
        return size;
    };
    return {dimension(s[15]&255u,(s[7]>>24)&3u,s[18]),dimension(s[15]>>8,(s[7]>>26)&3u,s[19])};
}

// Published at the source boundary. Neither the renderer nor retained motion
// frames consult the transfer address, page epochs or a mutable palette slot.
struct Texture {
    std::array<std::shared_ptr<const Image>,7> images;
    std::shared_ptr<const Palette> palette;
    std::uint32_t width{},height{},levels{1},texa{},palette_format{},palette_first{};
    bool aem{};
    using Key=std::array<std::uint64_t,21>;
    bool expands_alpha() const {
        const auto format=images[0]->format;
        return palette ? palette_format==2 || palette_format==0x0a :
            format==1 || format==0x31 || format==2 || format==0x0a || format==0x32 || format==0x3a;
    }
    Key key() const {
        Key out{};
        for(unsigned i=0;i<levels;++i) {
            out[i*2]=images[i]->id;out[i*2+1]=images[i]->revision;
        }
        out[14]=palette ? palette->id : 0;out[15]=palette ? palette->revision : 0;
        out[16]=(std::uint64_t(width)<<32)|height;
        const bool alpha=expands_alpha();
        out[17]=levels;out[18]=alpha ? texa : 0;
        out[19]=palette ? (std::uint64_t(palette_format)<<32)|palette_first : 0;
        out[20]=alpha && aem;
        return out;
    }
    // The decoded value uses immutable pixel revisions, not logical object IDs.
    // Compare the common single-level image and CLUT before any lower mips.
    struct DecodedKey {
        std::uint64_t base{},palette_revision{};
        std::uint32_t width{},height{},levels{},texa{},palette_format{},palette_first{};
        bool aem{};
        std::array<std::uint64_t,6> mips{};
        auto operator<=>(const DecodedKey &) const =default;
    };
    DecodedKey decoded_key() const {
        const bool alpha=expands_alpha();
        DecodedKey out{images[0]->pixels->revision,palette ? palette->revision : 0,
            width,height,levels,alpha ? texa : 0,palette ? palette_format : 0,
            palette ? palette_first : 0,alpha && aem};
        for(unsigned i=1;i<levels;++i)out.mips[i-1]=images[i]->pixels->revision;
        return out;
    }
};
using TextureLease=std::shared_ptr<const Texture>;

} // namespace ps2::renderer::gpu::hw::native_image
