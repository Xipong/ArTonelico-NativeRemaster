#pragma once

#include "at1_tim2_transfer.hpp"
#include "at1_scene_source.hpp"
#include "source_memory_revision.hpp"
#include <stdexcept>

namespace ps2::at1_glyph_cache {
inline constexpr unsigned descriptor=0xadeae0,pixels=0xc2ee20;
// The singleton font cache has its own source identity. Its descriptor retains
// CPU allocation bookkeeping, but never names a native image or palette.
inline constexpr std::uint64_t object=0xc900000000000001ull;
enum class Author : unsigned { upload, text, record };
struct Source {unsigned first,bytes,hash;source_memory_revision::Proof proof;};
inline constexpr Source sources[]{
    {0x131708,0x384,0xf5d4da65,source_memory_revision::Proof::glyph_upload},
    {0x131c2c,0x2e8,0x6f14a02c,source_memory_revision::Proof::glyph_text},
    {0x12cd90,0x3c8,0x8b69faa1,source_memory_revision::Proof::glyph_record},
};
static_assert([] {for(const auto &s:sources) {
    if(!source_memory_revision::covers_code(s.proof,s.first,s.bytes))return false;}
    return true;}());
inline bool source_matches(Author author) noexcept {
    const auto index=static_cast<unsigned>(author);
    if(index>=std::size(sources))return false;
    const auto source=sources[index];
    static std::array<source_memory_revision::CachedCheck,std::size(sources)> checks;
    return checks[index].matches(source_memory_revision::revision(PS2_RAM,source.proof),[=] {
        unsigned hash=2166136261u;
        for(unsigned i=0;i<source.bytes;++i)hash=(hash^PS2_RAM[source.first+i])*16777619u;
        return hash==source.hash && (author!=Author::record ||
            (ld64(0xa76eb0)==0xd03e400000008001ull && ld64(0xa76eb8)==0xfff4124124124126ull));
    });
}
inline void require_source(Author author=Author::upload) {
    if(!source_matches(author))throw std::runtime_error("Native glyph source changed");
}
inline scene_source::ImageSource image_source() noexcept {return {object,0,0};}
inline scene_source::PaletteSource palette_source(std::uint64_t tex0) {
    require_source();
    if(((tex0>>20)&63u)!=20 || ((tex0>>51)&15u) || ((tex0>>55)&1u))
        throw std::runtime_error("Native glyph palette selection changed");
    return {{object,1,0},unsigned(tex0>>56&15u)*16,16,0,0,
        scene_source::PaletteSource::Order::index4};
}
inline at1_tim2_transfer::Upload image(bool palette,unsigned address=0) {
    require_source();
    if((palette && (ld16(descriptor+10)!=0 || ld16(descriptor+16)!=1)) ||
       (!palette && (ld16(descriptor+8)!=20 || ld16(descriptor+14)!=8 ||
         ld16(descriptor+22)!=512 || ld16(descriptor+24)!=512)))
        throw std::runtime_error("Native glyph image dimensions changed");
    if(!address)address=ld32(descriptor+(palette?100:96));
    address=ram_address::offset(address);
    const auto bytes=palette ? 256u : 131072u;
    if(!address || address>kRamSize-bytes)
        throw std::runtime_error("Native glyph image exceeds RAM");
    return {{object,unsigned(palette),0},palette?16u:512u,palette?4u:512u,
        palette?0u:20u,0,0,{PS2_RAM+address,bytes},false};
}
inline void publish(Cpu &c,unsigned display,bool palette,unsigned address) {
    const auto value=image(palette,address);
    const auto consume=at1_tim2_transfer::submit.load(std::memory_order_acquire);
    if(!consume || !consume(c,display,value))
        throw std::runtime_error("Native glyph publication failed");
    c.r[2].d[0]=0;
}
// Preserve the original allocator results and descriptor stores. A failed
// image allocation keeps its payload pointer but has no initial publication.
inline void construct(Cpu &c,bool palette) {
    require_source();
    if(ram_address::offset(c.r[palette?16:17].w[0])!=descriptor)
        throw std::runtime_error("Native glyph constructor descriptor changed");
    // The source palette author has no failed-allocation branch: a negative
    // result sign-extends into its SDK format field. It owns no valid image.
    if(palette && std::int32_t(ld32(descriptor+4))<0)
        throw std::runtime_error("Native glyph palette allocation failed");
    if(!palette && std::int32_t(ld32(descriptor))<0) {c.r[2].d[0]=6;return;}
    publish(c,0,palette,c.r[18].w[0]);
}
// The original 10694C call and its continuation precede this publication.
// It drains readers of the old revision even if the display call yields.
inline void refresh(Cpu &c,bool palette) {
    require_source();
    if(palette && ram_address::offset(c.r[17].w[0])!=descriptor)
        throw std::runtime_error("Native glyph refresh descriptor changed");
    const auto display=ram_address::offset(c.r[16].w[0]);
    if(!display || display>kRamSize-52)
        throw std::runtime_error("Native glyph display changed");
    publish(c,display,palette,palette?ld32(descriptor+100):pixels);
}
} // namespace ps2::at1_glyph_cache
