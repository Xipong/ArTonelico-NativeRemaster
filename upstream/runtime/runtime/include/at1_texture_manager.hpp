#pragma once
#include "at1_source_witness.hpp"

#include "at1_tim2_transfer.hpp"
#include "at1_scene_source.hpp"
#include "at1_glyph_cache.hpp"
#include "at1_surface_source.hpp"
#include "ps2/generated.hpp"
#include "source_memory_revision.hpp"
#include <stdexcept>
#include <string>

namespace ps2::at1_texture_manager {
inline constexpr unsigned descriptors=0xadeae0,stride=320,count=4181;

// The cold caption catalogue can supply a process-lifetime indexed plane.
// Admit authored battle annotation sheets only, never palette uploads or
// unrelated image consumers. Their exact index contents are checked by paint.
inline constexpr unsigned battle_ring_descriptor=descriptors+789u*stride;
inline constexpr unsigned battle_turn_descriptor=descriptors+810u*stride;
using BattleAnnotationPaint=std::span<const std::uint8_t> (*)(const at1_tim2_transfer::RamUpload &);
inline std::atomic<BattleAnnotationPaint> battle_annotation_paint{};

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
    if(!check.matches(source_memory_revision::revision(ram_identity(),proof),[&] {
        return !binding.code.empty() && binding.code.size()<=kRamSize && source_memory_revision::covers_code(
            proof,binding.address,binding.code.size()) &&
            !std::memcmp(ram_access_range(binding.address,binding.code.size()),
                         binding.code.data(),binding.code.size());
    }))throw std::runtime_error("Native texture upload source changed");
}

inline bool span(unsigned address,std::uint64_t bytes) noexcept {
    return address && address<=kRamSize && bytes<=kRamSize-address;
}
inline unsigned descriptor(const Cpu &c,bool palette) {
    const auto index=c.r[palette ? 18 : 17].w[0];
    const auto address=ram_address::offset(c.r[16].w[0]);
    if(index>=count || address!=descriptors+index*stride ||
       !span(address,stride) || ld16(address+82)!=1)
        throw std::runtime_error("Invalid source texture-manager descriptor");
    return address;
}

inline unsigned indexed_descriptor(unsigned index) {
    if(index>=count)throw std::runtime_error("Invalid source texture index");
    return descriptors+index*stride;
}
inline void require_manager_source() {
    if (!source_witness::matches(source_witness::Proof::texture_lifecycle))
        throw std::runtime_error("Native texture lifecycle source changed");
}

inline scene_source::ImageSource image_source(unsigned address) noexcept {
    return address==at1_glyph_cache::descriptor ? at1_glyph_cache::image_source() :
        scene_source::ImageSource{address,0,0};
}
// Only slots 2..4 are GPU-owned display/capture textures. Their former
// placement and payload fields are not a RAM source, even on a cache miss.
inline constexpr unsigned surface_index(unsigned address) noexcept {
    const auto delta=address-(descriptors+2u*stride);
    return delta<=2u*stride && delta%stride==0 ? 2u+delta/stride : 0u;
}
inline bool surface_ready(unsigned address) {
    return at1_surface_source::texture_ready(surface_index(address));
}
inline bool image_ready(unsigned address) {
    address=ram_address::offset(address);
    if(surface_ready(address))return true;
    return at1_tim2_transfer::published(image_source(address));
}
inline void resume_image_author(Cpu &c,std::uint64_t source) {c.r[4].d[0]=source;}
inline void resume_image_from_stack(Cpu &c) {set32(c.r[4],ld32(c.r[29].w[0]+240u));}
inline bool palette_ready(unsigned address) {
    address=ram_address::offset(address);
    // Display and capture colors are direct-color surfaces, with no CLUT
    // publication to wait for. Never enter the retired placement/upload path.
    if(surface_ready(address))return true;
    if(!span(address,stride))throw std::runtime_error("Invalid source palette descriptor");
    return at1_tim2_transfer::published({address==at1_glyph_cache::descriptor ?
        at1_glyph_cache::object : address,1,ld16(address+304)});
}
inline void select_palette(unsigned address,std::uint16_t bank) {
    if(ld16(address+304)==bank)return;
    st16(address+304,bank);
    at1_tim2_transfer::changed_descriptor(address);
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

inline at1_tim2_transfer::RamUpload image_payload(unsigned address,bool palette,unsigned bank,
                                                unsigned source_pc=0,unsigned return_pc=0) {
    using namespace at1_tim2_transfer;
    if(surface_index(ram_address::offset(address)))
        throw std::runtime_error("Native surface texture has no RAM payload");
    if(address==at1_glyph_cache::descriptor) {
        if(bank)throw std::runtime_error("Invalid glyph palette bank");
        return {at1_glyph_cache::image(palette)};
    }
    Upload upload;
    upload.source={address,unsigned(palette),palette ? bank : 0u};
    upload.format=ld16(address+(palette ? 10 : 8));
    const auto source_pointer=ld32(address+(palette ? 100 : 96));
    const auto base=ram_address::offset(source_pointer);
    auto pixels=std::uint64_t(base);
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
    // Validate the allocation base before a palette bank can turn a null
    // pointer into a superficially valid address in low EE RAM.
    if(!base || base>=kRamSize || pixels>kRamSize || !span(unsigned(pixels),bytes))
        throw std::runtime_error("Source texture-manager payload exceeds RAM: descriptor="+
            std::to_string(address)+" pointer="+std::to_string(source_pointer)+
            " offset="+std::to_string(pixels)+" part="+std::to_string(unsigned(palette))+
            " bank="+std::to_string(bank)+" format="+std::to_string(upload.format)+
            " width="+std::to_string(upload.width)+" height="+std::to_string(upload.height)+
            " bytes="+std::to_string(bytes)+" source_pc="+std::to_string(source_pc)+
            " return_pc="+std::to_string(return_pc));
    if(!upload.valid(bytes))throw std::runtime_error("Invalid source texture-manager image");
    return {upload,unsigned(pixels),std::size_t(bytes)};
}
inline at1_tim2_transfer::Upload image(unsigned address,bool palette,unsigned bank) {
    return image_payload(address,palette,bank).observe();
}
inline at1_tim2_transfer::Upload image(unsigned address,bool palette) {
    return image(address,palette,palette ? unsigned(ld16(address+304)) : 0u);
}

inline void ensure(Cpu &c,unsigned address,bool palette,unsigned bank,unsigned display=0,
                   unsigned source_pc=0) {
    if(surface_ready(ram_address::offset(address)))return;
    const auto owner=image_source(address);
    const scene_source::ImageSource identity{owner.object,unsigned(palette),palette?bank:0u};
    if(!at1_tim2_transfer::published(identity)) {
        auto payload=image_payload(address,palette,bank,source_pc,c.r[31].w[0]);
        const auto paint=!palette && (address==battle_turn_descriptor || address==battle_ring_descriptor) ?
            battle_annotation_paint.load(std::memory_order_acquire) : nullptr;
        if(paint) {
            if(const auto replacement=paint(payload);!replacement.empty()) {
                payload={payload.value};
                payload.value.pixels=replacement;
            }
        }
        if(!payload.publish(c,display))
            throw std::runtime_error("Source texture publication failed");
    }
    const auto shift=palette?51u:20u;
    const auto mask=std::uint64_t(palette?15u:63u)<<shift;
    const auto format=std::uint64_t(ld16(address+(palette?10:8)));
    st64(address+32,(ld64(address+32)&scene_source::material_texture_fields&~mask)|(format<<shift));
}

// 10A534 owns a preload request and its source skip flags. Native publication
// has no placement allocation, eviction, address table or transfer envelope.
inline void preload(Cpu &c,const UploadBinding &binding) {
    require_upload_source(binding);
    const auto address=indexed_descriptor(c.r[4].w[0]),flags=c.r[5].w[0];
    if(ld16(address+82)!=1)throw std::runtime_error("Unloaded source texture preload");
    if(!(flags&2u) && ld16(address+16))ensure(c,address,true,0,0,0x10a534);
    if(!(flags&1u))ensure(c,address,false,0,0,0x10a534);
    if((flags&3u)!=3u)set32(c.r[2],1);
    c.budget-=22;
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
    const auto pixels=ram_address::offset(ld32(address+100));
    const auto height=ld16(address+16);
    const auto bytes=std::size_t(height)*32;
    if(!span(pixels,bytes))throw std::runtime_error("Source normalized palette exceeds RAM");
    const at1_tim2_transfer::RamUpload value{{{address,1,0},16,height,2,{}},pixels,bytes};
    if(!value.publish(c,0))
        throw std::runtime_error("Source normalized palette publication failed");
    set32(c.r[2],0);
    c.r[15].d[0]=ld64(c.r[16].w[0]+32u);
}

// Enter after the original CPU loader completes. The descriptor identifies
// source pixels and a requested bank; the publication cache owns readiness.
inline void upload(Cpu &c,bool palette) {
    require_manager_source();
    const auto address=descriptor(c,palette);
    const auto display=ram_address::offset(c.r[palette ? 17 : 18].w[0]);
    if(!span(display,52))throw std::runtime_error("Invalid source texture-manager display");
    const auto bank=palette?unsigned(ld16(address+304)):0u;
    ensure(c,address,palette,bank,display,palette ? 0x10cdc0 : 0x10cc28);
    if(palette)st16(address+306,std::uint16_t(bank));
    c.budget-=palette?27:16;
    set32(c.r[2],1);
}

inline void retire(Cpu &c,unsigned address) {
    const auto physical=ram_address::offset(address);
    if(address && (!span(physical,stride) || (physical&15u)))
        throw std::runtime_error("Invalid retired texture descriptor");
    const auto consume=at1_tim2_transfer::retire.load(std::memory_order_acquire);
    if(!consume)throw std::runtime_error("Source texture retirement is not installed");
    const auto object=physical==at1_glyph_cache::descriptor ? at1_glyph_cache::object : physical;
    // The global manager reset preserves independent native owners such as
    // HiP. Its own native glyph cache must be retired explicitly.
    if(!physical) {
        at1_tim2_transfer::invalidate_descriptors();
        at1_tim2_transfer::invalidate(at1_glyph_cache::object);
        consume(c,at1_glyph_cache::object);
    } else at1_tim2_transfer::invalidate(object);
    consume(c,object);
}
inline void finish_source_reset(Cpu &c) {
    c.r[31].d[0]=ld64(c.r[29].w[0]);c.budget-=3;
    set32(c.r[29],c.r[29].w[0]+16u);c.pc=c.r[31].w[0];
}
inline void retire_indexed_source(Cpu &c) {
    require_manager_source();retire(c,indexed_descriptor(c.r[4].w[0]));
}
inline void source_loaded(Cpu &c) {set32(c.r[2],1);}
} // namespace ps2::at1_texture_manager
