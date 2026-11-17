#pragma once
// Narrow lossless ownership for the witnessed B01 TIM1 format. No alpha/STP
// reinterpretation, GS upload or native rendering is implied by preparation.
#include <array>
#include <cstdint>
#include <span>
#include <vector>
#include <new>
#include <utility>
namespace at1::tim1_owned {
struct Texture {
    std::array<std::uint16_t,256> palette{},gs_palette{};
    std::vector<std::uint8_t> indices;
};
inline bool prepare_b01(std::span<const std::uint8_t> file,Texture&out) noexcept {
    // Fixed validated scope: one 256-entry 16-bit CLUT and a 256x256 indexed8
    // plane, zero transfer origins. All extents must exactly consume the file.
    if(file.size()!=66080)return false;
    const auto u16=[&](unsigned p){return unsigned(file[p])|(unsigned(file[p+1])<<8);};
    const auto u32=[&](unsigned p){return std::uint32_t(u16(p))|(std::uint32_t(u16(p+2))<<16);};
    if(u32(0)!=0x10||u32(4)!=9||u32(8)!=524||u32(12)!=0||u16(16)!=256||u16(18)!=1||
       u32(532)!=65548||u32(536)!=0||u16(540)!=128||u16(542)!=256)return false;
    try {
        Texture next;
        for(unsigned i=0;i<256;++i){
            const auto value=std::uint16_t(u16(20+i*2));next.palette[i]=value;
            // Original 109798 permutes the middle eight-entry groups per 32.
            const auto destination=(i&~24u)|((i&8u)<<1)|((i&16u)>>1);
            next.gs_palette[destination]=value;
        }
        next.indices.assign(file.begin()+544,file.end());
        out=std::move(next);return true;
    }catch(const std::bad_alloc&){return false;}
}
// Palette-only GS transfer stream. Destination allocation/lifetime is external.
// Does not queue or execute the upload and does not upload the indexed plane.
inline bool palette_transfer(const Texture&t,unsigned destination_block,std::vector<std::uint8_t>&out) noexcept {
    if(destination_block>0x3fff||t.indices.size()!=65536)return false;
    try {
        std::vector<std::uint8_t> stream(96+512);
        const auto put=[&](unsigned at,std::uint64_t x){for(unsigned i=0;i<8;++i)stream[at+i]=std::uint8_t(x>>(8*i));};
        put(0,0x1000000000000004ull);put(8,14);
        put(16,(std::uint64_t(destination_block)<<32)|(1ull<<48)|(2ull<<56));put(24,0x50);
        put(32,0);put(40,0x51);put(48,16ull|(16ull<<32));put(56,0x52);put(64,0);put(72,0x53);
        put(80,0x0800000000008020ull);put(88,0);
        for(unsigned i=0;i<256;++i){stream[96+i*2]=std::uint8_t(t.gs_palette[i]);stream[97+i*2]=std::uint8_t(t.gs_palette[i]>>8);}
        out=std::move(stream);return true;
    }catch(const std::bad_alloc&){return false;}
}

// Image-only stream for the same witnessed format. The source padding service
// leaves this exact 256x256 plane unchanged. Caller owns allocation/GS fences;
// a valid 14-bit block number alone is not a VRAM capacity/lifetime guarantee.
inline bool image_transfer(const Texture&t,unsigned destination_block,std::vector<std::uint8_t>&out) noexcept {
    if(destination_block>0x3fff||t.indices.size()!=65536)return false;
    try {
        std::vector<std::uint8_t> stream(96+65536);
        const auto put=[&](unsigned at,std::uint64_t x){for(unsigned i=0;i<8;++i)stream[at+i]=std::uint8_t(x>>(8*i));};
        put(0,0x1000000000000004ull);put(8,14);
        put(16,(std::uint64_t(destination_block)<<32)|(4ull<<48)|(19ull<<56));put(24,0x50);
        put(32,0);put(40,0x51);put(48,256ull|(256ull<<32));put(56,0x52);put(64,0);put(72,0x53);
        put(80,0x0800000000009000ull);put(88,0);
        for(unsigned i=0;i<65536;++i)stream[96+i]=t.indices[i];
        out=std::move(stream);return true;
    }catch(const std::bad_alloc&){return false;}
}

}
