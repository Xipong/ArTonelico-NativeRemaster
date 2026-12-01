#pragma once

// Small source-owned fixture builders. No GPU backend or graphics-memory image
// is linked into tests of the immutable image/HD consumer contract.
#include "at1_hd_textures.hpp"
#include "native_image_binding.hpp"
#include "replacement_stream.hpp"
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <stdexcept>

namespace hdtest {
namespace owned=ps2::renderer::gpu::hw::native_image;
using Bytes=std::vector<std::uint8_t>;
using Pixels=std::vector<std::uint32_t>;
inline constexpr unsigned PSMCT32=0, PSMCT24=1, PSMCT16=2, PSMCT16S=10,
    PSMT8=19, PSMT4=20, PSMT8H=27, PSMT4HL=36, PSMT4HH=44;
inline unsigned checks{};
inline void check(bool result,const char *message) {
    ++checks;
    if (!result) throw std::runtime_error(message);
}
inline Bytes bytes(std::size_t count,std::uint32_t seed) {
    Bytes result(count);
    for (auto &value:result) {
        seed=seed*1664525u+1013904223u;
        value=std::uint8_t(seed>>24);
    }
    return result;
}
inline void put32(Bytes &data,std::size_t at,std::uint32_t value) {
    for (unsigned i=0;i<4;++i) data[at+i]=std::uint8_t(value>>(8*i));
}
inline Bytes dds(unsigned width,unsigned height,unsigned format=3) {
    const auto words=format==1?2u:4u;
    Bytes result(128+((width+3)/4)*((height+3)/4)*words*4);
    put32(result,0,0x20534444);put32(result,4,124);put32(result,8,0x81007);
    put32(result,12,height);put32(result,16,width);put32(result,20,unsigned(result.size()-128));
    put32(result,76,32);put32(result,80,4);
    put32(result,84,format==1?0x31545844:format==2?0x33545844:0x35545844);
    put32(result,108,0x1000);
    for (std::size_t at=128;at<result.size();at+=words*4) {
        const auto color=at+(format==1?0:8);
        put32(result,color,0x07e0f800);put32(result,color+4,0xe4e4e4e4);
        if (format==3) {put32(result,at,0x68880080);put32(result,at+4,0xfac688fa);}
        if (format==2) {put32(result,at,0x76543210);put32(result,at+4,0xfedcba98);}
    }
    return result;
}
inline void save(const std::filesystem::path &path,const Bytes &data) {
    std::ofstream out(path,std::ios::binary);
    out.write(reinterpret_cast<const char *>(data.data()),std::streamsize(data.size()));
    check(bool(out),"fixture write failed");
}
inline Bytes packed(unsigned format,const Pixels &samples) {
    const auto bits=owned::bits_per_sample(format);
    check(bits!=0,"fixture format unsupported");
    Bytes result((samples.size()*bits+7)/8);
    for (std::size_t i=0;i<samples.size();++i)
        for (unsigned bit=0;bit<bits;++bit)
            result[(i*bits+bit)/8]|=std::uint8_t(((samples[i]>>bit)&1u)<<((i*bits+bit)%8));
    return result;
}
inline void texa(owned::Texture &texture,std::uint64_t value) {
    texture.texa=unsigned(value&255)|unsigned((value>>24)&0xff00u);
    texture.aem=(value&0x8000u)!=0;
}
inline at1::hd::Request request(unsigned format,unsigned tw,unsigned th,
                                unsigned palette_format=0,unsigned first=0,unsigned csm=0) {
    return {256ull|(2ull<<14)|(std::uint64_t(format)<<20)|(std::uint64_t(tw)<<26)|
            (std::uint64_t(th)<<30)|(1024ull<<37)|(std::uint64_t(palette_format)<<51)|
            (std::uint64_t(csm)<<55)|(std::uint64_t(first)<<56),
            palette_format==2 || palette_format==10 ? (0x33ull<<32)|0x8055ull : 0x8000000080ull,0,false};
}
inline owned::Texture image(owned::Registry &registry,const at1::hd::Request &request,
                             std::span<const std::uint8_t> payload,unsigned object=1) {
    owned::Texture result;
    result.width=1u<<((request.tex0>>26)&15);result.height=1u<<((request.tex0>>30)&15);
    result.images[0]=registry.upload({object,0,0},
        {result.width,result.height,unsigned((request.tex0>>20)&63)},payload);
    check(bool(result.images[0]),"native source publication failed");
    texa(result,request.texa);
    return result;
}
inline owned::Texture image(owned::Registry &registry,const at1::hd::Request &request,
                             const Pixels &pixels,unsigned object=1) {
    return image(registry,request,packed(unsigned((request.tex0>>20)&63),pixels),object);
}
inline void palette(owned::Registry &registry,owned::Texture &texture,
                    unsigned format,const Pixels &colors,unsigned first=0) {
    std::array<std::uint32_t,512> entries{};std::bitset<512> valid;
    for (unsigned i=0;i<colors.size();++i) {entries[first+i]=colors[i];valid.set(first+i);}
    texture.palette_format=format;texture.palette_first=first;
    texture.palette=registry.intern_palette(entries,valid);
}
struct Source {
    Bytes bytes;
    at1::hd::Request request;
    owned::Texture texture;
    unsigned cpsm{},csa{},csm{};
};
inline Source source(unsigned format,unsigned tw,unsigned th,std::uint64_t clamp=0,
                     unsigned cpsm=0,unsigned csa=0,unsigned csm=0,unsigned object=1) {
    Source source;
    source.cpsm=cpsm;source.csa=csa;source.csm=csm;
    source.request=request(format,tw,th,cpsm,csa,csm);source.request.clamp=clamp;
    source.bytes=bytes(((std::size_t(1)<<(tw+th))*owned::bits_per_sample(format)+7)/8,format+tw*10+th);
    owned::Registry registry;
    source.texture=image(registry,source.request,source.bytes,object);
    const auto count=ps2::renderer::gpu::replacement::palette_entries(format);
    if (count) {
        const unsigned width=csm?count:16,height=csm?1:16;
        auto payload=bytes(width*height*owned::bits_per_sample(cpsm)/8,17+cpsm);
        if (cpsm==2 || cpsm==10) payload[0]=payload[1]=0;
        const auto palette_source=registry.upload({object,1,0},{width,height,cpsm},payload);
        source.texture.palette_first=count==16?(csa&15u)*16:0;
        source.texture.palette_format=cpsm;
        source.texture.palette=registry.load_palette({},*palette_source,
            {source.texture.palette_first,count,0,0,csm?owned::PaletteOrder::linear:
             count==16?owned::PaletteOrder::csm1_4:owned::PaletteOrder::csm1_8});
        check(bool(source.texture.palette),"native palette publication failed");
    }
    return source;
}
} // namespace hdtest
