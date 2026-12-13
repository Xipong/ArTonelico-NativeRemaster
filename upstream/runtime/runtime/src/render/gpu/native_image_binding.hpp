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
    std::uint32_t width{},height{},levels{1},texa{},palette_format{};
    bool aem{};
    bool expands_alpha() const {
        const auto format=images[0]->format;
        return palette ? palette_format==2 || palette_format==0x0a :
            format==1 || format==0x31 || format==2 || format==0x0a || format==0x32 || format==0x3a;
    }
    // Published views distinguish source lifetimes. Decoded GPU storage can
    // be shared when different owners publish the same immutable pixels.
    enum class Identity { publication, pixels };
    struct Key {
        std::uint64_t base{},palette{};
        std::uint32_t width{},height{},levels{},palette_format{},texa{};
        bool aem{};
        std::array<std::uint64_t,6> mips{};
        auto operator<=>(const Key &) const =default;
    };
    Key key(Identity identity=Identity::publication) const {
        const auto revision=[&](unsigned level) {
            const auto &image=*images[level];
            return identity==Identity::pixels ? image.pixels->revision : image.revision;
        };
        const bool alpha=expands_alpha();
        Key out{revision(0),palette ? palette->revision : 0,width,height,levels,
            palette ? palette_format : 0,alpha ? texa : 0,alpha && aem};
        for(unsigned i=1;i<levels;++i)out.mips[i-1]=revision(i);
        return out;
    }
};
using TextureLease=std::shared_ptr<const Texture>;

} // namespace ps2::renderer::gpu::hw::native_image
