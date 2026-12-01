#pragma once

#include "at1_tim2_transfer.hpp"
#include "at1_scene_source.hpp"
#include "at1_glyph_cache.hpp"
#include "ps2/generated.hpp"
#include "source_memory_revision.hpp"
#include <stdexcept>

namespace ps2::at1_texture_manager {
inline constexpr unsigned descriptors=0xadeae0,stride=320;

struct UploadBinding {
    unsigned address{};
    std::span<const std::uint8_t> code;
};
inline void require_upload_source(const UploadBinding &binding) {
    static source_memory_revision::CachedCheck check;
    static const std::uint8_t *identity{};
    static unsigned address{};
    static std::size_t bytes{};
    if(identity!=binding.code.data() || address!=binding.address || bytes!=binding.code.size()) {
        check={};identity=binding.code.data();address=binding.address;bytes=binding.code.size();
    }
    constexpr auto proof=source_memory_revision::Proof::texture_upload;
    if(!check.matches(source_memory_revision::revision(PS2_RAM,proof),[&] {
        return !binding.code.empty() && binding.code.size()<=kRamSize && source_memory_revision::covers_code(
            proof,binding.address,binding.code.size()) &&
            !std::memcmp(PS2_RAM+binding.address,binding.code.data(),binding.code.size());
    }))throw std::runtime_error("Native texture upload source changed");
}

inline bool span(unsigned address,std::uint64_t bytes) noexcept {
    return address && address<=kRamSize && bytes<=kRamSize-address;
}
inline unsigned descriptor(const Cpu &c,bool palette) {
    const auto index=c.r[palette ? 18 : 17].w[0];
    const auto address=ram_address::offset(c.r[16].w[0]);
    if(index>(kRamSize-descriptors-stride)/stride || address!=descriptors+index*stride ||
       !span(address,stride) || ld16(address+82)!=1)
        throw std::runtime_error("Invalid source texture-manager descriptor");
    return address;
}

inline scene_source::ImageSource image_source(unsigned address) noexcept {
    return address==at1_glyph_cache::descriptor ? at1_glyph_cache::image_source() :
        scene_source::ImageSource{address,0,0};
}
inline scene_source::PaletteSource palette_source(unsigned address,std::uint64_t tex0) {
    if(!span(address,stride))throw std::runtime_error("Invalid source palette descriptor");
    if(address==at1_glyph_cache::descriptor)return at1_glyph_cache::palette_source(tex0);
    const auto format=unsigned(tex0>>20)&63u;
    const bool eight=format==0x13 || format==0x1b;
    const bool four=format==0x14 || format==0x24 || format==0x2c;
    if((!eight && !four) || !ld16(address+16))return {};
    const auto csa=unsigned(tex0>>56)&31u;
    const bool linear=(tex0>>55)&1u;
    scene_source::PaletteSource source;
    // CF14 commits the uploaded bank to +306. +304 is only the requested
    // bank and may already name a later source update.
    source.image={address,1,ld16(address+306)};
    source.first=linear ? (csa*16)&511u : eight ? 0u : (csa&15u)*16;
    source.count=eight ? 256u : 16u;
    source.order=linear ? scene_source::PaletteSource::Order::linear :
        eight ? scene_source::PaletteSource::Order::index8 : scene_source::PaletteSource::Order::index4;
    // Pinned 10E194 authors CBW=1 and COU=0, then records its selected COV
    // in the source CPU latch. Read that completed write, not mutable actor
    // parameters which may change while a resource callback is suspended.
    source.row=linear ? ld32(0xc26534)&1023u : 0u;
    return source;
}

inline at1_tim2_transfer::Upload image(unsigned address,bool palette,unsigned bank) {
    using namespace at1_tim2_transfer;
    if(address==at1_glyph_cache::descriptor) {
        if(bank)throw std::runtime_error("Invalid glyph palette bank");
        return at1_glyph_cache::image(palette);
    }
    Upload upload;
    upload.source={address,unsigned(palette),palette ? bank : 0u};
    upload.format=ld16(address+(palette ? 10 : 8));
    upload.block=ld32(address+(palette ? 4 : 0));
    upload.pitch=palette ? 64 : unsigned(ld16(address+14))*64;
    auto pixels=std::uint64_t(ram_address::offset(ld32(address+(palette ? 100 : 96))));
    if(palette) {
        const auto indexed=ld16(address+8);
        const bool eight=indexed==0x13 || indexed==0x1b;
        const bool four=indexed==0x14 || indexed==0x24 || indexed==0x2c;
        if(!eight && !four)throw std::runtime_error("Invalid source palette image format");
        upload.width=eight ? 16 : 8;
        upload.height=eight ? 16 : 2;
        // 10CAA8 normalizes a multi-palette CT16 descriptor through 10A720:
        // CSM2 addresses its complete 16-wide source, rather than one CSM1 bank.
        if(upload.format==2 && ld16(address+16)>=2 && (ld64(address+32)&(1ull<<55))) {
            upload.width=16;upload.height=ld16(address+16);
        }
        const auto bank_bytes=(upload.format==2 ? 2u : 4u)*(eight ? 256u : 16u);
        pixels+=std::uint64_t(upload.source.bank)*bank_bytes;
    } else {
        upload.width=ld16(address+22);upload.height=ld16(address+24);
    }
    const auto bytes=(std::uint64_t(upload.width)*upload.height*transfer_bits(upload.format)+7u)/8u;
    // The pinned source SDK truncates incomplete quadwords. Such a partial
    // upload is not an immutable whole image and cannot acquire this owner.
    if(bytes&15u)throw std::runtime_error("Incomplete source texture-manager image");
    if(pixels>kRamSize || !span(unsigned(pixels),bytes))
        throw std::runtime_error("Source texture-manager payload exceeds RAM");
    upload.pixels={PS2_RAM+unsigned(pixels),std::size_t(bytes)};
    if(!upload.valid())throw std::runtime_error("Invalid source texture-manager image");
    return upload;
}
inline at1_tim2_transfer::Upload image(unsigned address,bool palette) {
    return image(address,palette,palette ? unsigned(ld16(address+304)) : 0u);
}

// 10A534 preloads bank zero after its original allocator/eviction result.
// Its removed 10CA18 call only emits TEXFLUSH; it does not flush a display
// object. Publication therefore occupies this same position in the native
// queue, after prior submissions and before later display work.
inline void preload(Cpu &c,bool palette,const UploadBinding &binding) {
    require_upload_source(binding);
    const auto address=descriptor(c,false); // both source paths retain the index in s1
    if(palette) {
        const auto block=ld32(address+4),base=ld32(0xa7a748);
        if(block<base || block-base>=256)
            throw std::runtime_error("Invalid source preload palette residency");
        st32(0xc25520+4*(block-base),c.r[17].w[0]);
        st64(address+32,(ld64(address+32)&ld64(0xa76d00))|
            (std::uint64_t(block)<<37)|(std::uint64_t(ld16(address+10))<<51));
        c.budget-=22;
    } else {
        c.budget-=2;
        if(c.r[15].sd[0]<0) {c.pc=0x10a700;return;}
        st64(address+32,(ld64(address+32)&0xfffffffffc0fc000ull)|
            std::uint64_t(ld32(address))|(std::uint64_t(ld16(address+8))<<20));
        c.budget-=10;
    }
    const auto value=image(address,palette,0);
    const auto consume=at1_tim2_transfer::submit.load(std::memory_order_acquire);
    if(!consume || !consume(c,0,value))
        throw std::runtime_error("Source texture preload publication failed");
    c.pc=palette ? 0x10a638u : 0x10a700u;
}

// 10A720 changes a loaded CT16 palette from banked CSM1 to its complete
// 16-wide source. The caller sets CSM2 only after this publication, so that
// later selector cannot be used to infer the image being published here.
inline void normalize_palette(Cpu &c,const UploadBinding &binding) {
    require_upload_source(binding);
    const auto address=ram_address::offset(c.r[16].w[0]);
    if(address<descriptors || (address-descriptors)%stride || !span(address,stride) ||
       ld16(address+82)!=1 || ld16(address+10)!=2)
        throw std::runtime_error("Invalid source CT16 palette normalization");
    const auto block=ld32(address+4);
    if(std::int32_t(block)<0) {set32(c.r[2],6);return;}
    const auto pixels=ram_address::offset(ld32(address+100));
    const auto height=ld16(address+16);
    const auto bytes=std::size_t(height)*32;
    if(!span(pixels,bytes))throw std::runtime_error("Source normalized palette exceeds RAM");
    const at1_tim2_transfer::Upload value{{address,1,0},16,height,2,block,64,
        {PS2_RAM+pixels,bytes}};
    const auto consume=at1_tim2_transfer::submit.load(std::memory_order_acquire);
    if(!value.valid() || !consume || !consume(c,0,value))
        throw std::runtime_error("Source normalized palette publication failed");
    set32(c.r[2],0);
}

// Enter after the original loader/allocator/eviction result. Preserve source
// descriptor and residency effects, then submit an owned image after pending
// display work. The original guest continuation survives a yielding flush.
inline bool upload(Cpu &c,bool palette,bool begin,unsigned depth) {
    const auto address=descriptor(c,palette);
    const auto display=ram_address::offset(c.r[palette ? 17 : 18].w[0]);
    if(!span(display,52))throw std::runtime_error("Invalid source texture-manager display");
    if(begin) {
        if(palette) {
            const auto block=ld32(address+4),base=ld32(0xa7a748);
            if(block<base || block-base>=256)
                throw std::runtime_error("Invalid source palette residency");
            st32(0xc25520+4*(block-base),c.r[18].w[0]);
            st64(address+32,(ld64(address+32)&ld64(0xa76d10))|
                (std::uint64_t(block)<<37)|(std::uint64_t(ld16(address+10))<<51));
            c.budget-=22;
        } else {
            st64(address+32,(ld64(address+32)&0xfffffffffc0fc000ull)|
                std::uint64_t(ld32(address))|(std::uint64_t(ld16(address+8))<<20));
            c.budget-=12;
        }
        if(ld32(display+48)) {
            c.r[4].d[0]=c.r[palette ? 17 : 18].d[0];
            const auto resume=palette ? 0x10ce94u : 0x10cd1cu;
            set32(c.r[31],resume);c.pc=0x10694c;c.budget-=2;
            if(depth<kMaxDepth)dispatch(c,0,depth+1);
            if(c.pc!=resume)return false;
        }
    }
    const auto value=image(address,palette);
    const auto consume=at1_tim2_transfer::submit.load(std::memory_order_acquire);
    if(!consume || !consume(c,display,value))
        throw std::runtime_error("Source texture-manager publication failed");
    c.pc=palette ? 0x10cf14u : 0x10cd58u;
    return true;
}

inline void retire(Cpu &c,unsigned address) {
    const auto physical=ram_address::offset(address);
    if(address && (!span(physical,stride) || (physical&15u)))
        throw std::runtime_error("Invalid retired texture descriptor");
    const auto consume=at1_tim2_transfer::retire.load(std::memory_order_acquire);
    if(!consume)throw std::runtime_error("Source texture retirement is not installed");
    // The global manager reset preserves independent native owners such as
    // HiP. Its own native glyph cache must be retired explicitly.
    if(!physical)consume(c,at1_glyph_cache::object);
    consume(c,physical==at1_glyph_cache::descriptor ? at1_glyph_cache::object : physical);
}
} // namespace ps2::at1_texture_manager
