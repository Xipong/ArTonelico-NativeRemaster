#pragma once

#include "at1_display_resources.hpp"
#include "ps2/cpu.hpp"
#include "ps2/memory.hpp"
#include "ps2/state.hpp"
#include "source_memory_revision.hpp"
#include <cstring>
#include <span>
#include <stdexcept>

namespace ps2::at1_display_source {
namespace model=::at1::display_resources;

struct Guard {
    std::uint32_t address{};
    std::span<const std::uint8_t> bytes;
};
struct Binding { std::span<const Guard> guards; };
inline model::Owner owner;
inline model::Snapshot snapshot() noexcept { return owner.snapshot(); }
inline void restore(const model::Snapshot &saved) {
    owner.restore(saved,scene_source::world_epoch.load(std::memory_order_acquire));
}
inline void state(state::Stream &stream) {
    auto saved=snapshot();
    stream.tag("display");
    stream.pod(saved.active);
    stream.pod(saved.serial);
    if (saved.active) {
        auto &r=saved.resources;
        stream.pod(r.object);stream.pod(r.lifetime);
        for (auto &id:r.colors) stream.pod(id.value);
        stream.pod(r.depth.value);
        stream.pod(r.spec.width);stream.pod(r.spec.height);
        stream.pod(r.spec.color);stream.pod(r.spec.depth);
        stream.pod(r.scanout.width);stream.pod(r.scanout.height);
        stream.pod(r.scanout.interlaced);stream.pod(r.scanout.frame_mode);
        stream.pod(saved.last_clear.enabled);
        stream.pod(saved.last_clear.rgba);stream.pod(saved.last_clear.depth);
        for(auto &id:saved.texture_colors)stream.pod(id.value);
    }
    if (stream.loading()) restore(saved);
}

inline bool source_matches(const Binding &binding) noexcept {
    static source_memory_revision::CachedCheck check;
    static const Guard *identity=nullptr;
    static std::size_t count{};
    if (identity!=binding.guards.data() || count!=binding.guards.size()) {
        check={};identity=binding.guards.data();count=binding.guards.size();
    }
    const auto revision=source_memory_revision::revision(ram_identity(),
        source_memory_revision::Proof::display_source);
    return check.matches(revision,[&] {
        if (binding.guards.empty()) return false;
        for (const auto &guard:binding.guards) {
            if (guard.bytes.empty() || guard.bytes.size()>kRamSize || !source_memory_revision::covers_code(
                    source_memory_revision::Proof::display_source,guard.address,guard.bytes.size()) ||
                std::memcmp(PS2_RAM+guard.address,guard.bytes.data(),guard.bytes.size())) return false;
        }
        return true;
    });
}

// Reserved source descriptors are bound by their authenticated counter
// author, never reconstructed from a framebuffer or texture address.
inline bool texture_source_matches() noexcept {
    constexpr auto proof=source_memory_revision::Proof::display_texture;
    constexpr std::array<std::array<unsigned,3>,2> spans{{
        {0x10d1ec,0x1c8,0x76fea735},{0x109f70,0xf4,0x89eeeb51}}};
    static_assert([=] {
        for(const auto &[first,bytes,hash]:spans) {
            (void)hash;
            if(!source_memory_revision::covers_code(proof,first,bytes))return false;
        }
        return true;
    }());
    static source_memory_revision::CachedCheck check;
    return check.matches(source_memory_revision::revision(ram_identity(),proof),[=] {
        for(const auto &[first,bytes,expected]:spans) {
            unsigned hash=2166136261u;
            for(unsigned i=0;i<bytes;++i)hash=(hash^PS2_RAM[first+i])*16777619u;
            if(hash!=expected)return false;
        }
        return true;
    });
}
inline model::SurfaceId texture_descriptor(unsigned index) noexcept {
    const auto &resources=owner.current();
    if(index<2 || index>3 || !resources ||
       resources->epoch!=scene_source::world_epoch.load(std::memory_order_acquire) ||
       !texture_source_matches())return {};
    return owner.texture_color(index-2);
}
inline std::uint64_t texture_policy() {
    const auto &resources=owner.current();
    if(!texture_source_matches() || !resources ||
       resources->epoch!=scene_source::world_epoch.load(std::memory_order_acquire) ||
       resources->spec!=model::SurfaceSpec{640,448,model::ColorFormat::rgb8,model::DepthFormat::unsigned16})
        throw std::runtime_error("Native display texture policy has no source owner");
    // 10D238 supplies format 1 and 640x448 to 10D288. Its source sizing
    // helper takes ceil(log2) for both axes: TW=10, TH=9, TCC=1, TFX=0.
    // Address, buffer width and obsolete CLD bits do not cross this boundary.
    return (1ull<<20)|(10ull<<26)|(9ull<<30)|(1ull<<34);
}
inline void bind_texture_descriptor(const Cpu &c) {
    const auto &resources=owner.current();
    const auto index=c.r[16].w[0];
    const auto sp=ram_address::offset(c.r[29].w[0]);
    if(!texture_source_matches() || !resources || index<2 || index>3 ||
       c.r[17].d[0]!=resources->object || c.r[18].d[0]!=0xade670 || c.r[19].d[0]!=0xade670 ||
       resources->epoch!=scene_source::world_epoch.load(std::memory_order_acquire) ||
       !sp || (sp&15u) || sp>kRamSize-48 || ld64(sp+32)!=0x1068f4)
        throw std::runtime_error("native display texture descriptor source changed");
    // 10D21C has already read the counter into T7. Descriptor 2 names the
    // previous parity, descriptor 3 the current parity. The frame caller
    // increments its counter before entering this author. Bind each iteration
    // separately so a source safe point does not replace an earlier selection.
    const auto bank=(c.r[15].w[0]&1u)^(index==2 ? 1u : 0u);
    owner.bind_texture_color(index-2,bank);
}

[[noreturn]] inline void unsupported(const char *what) {
    throw std::runtime_error(what);
}
inline std::uint32_t object_address(std::uint64_t value,unsigned bytes) {
    const auto at=ram_address::offset(std::uint32_t(value));
    if (value!=std::uint32_t(value) || !at || (at&15u) || at>kRamSize-bytes)
        unsupported("invalid native display source object");
    return at;
}

// This is the complete 33EF60 source publisher. No display register, GIF tag,
// framebuffer base or depth-buffer base is read to discover a render resource.
// The original caller still owns its frame counter, scratch cursor, clear
// policy and housekeeping. The queue retains the immutable resource set.
inline void publish(Cpu &c,const Binding &binding) {
    if (!source_matches(binding)) unsupported("native display source code changed");
    const auto submit=model::consumer.load(std::memory_order_acquire);
    if (!submit) unsupported("native display consumer is not installed");
    const auto caller=c.r[31].d[0];
    const bool first=caller==0x1067d4u,second=caller==0x1067e0u;
    const bool initializing=first || second;
    if (!initializing && caller!=0x1068bcu)
        unsupported("unowned native display publication caller");
    const auto object=object_address(c.r[initializing ? 18 : 16].d[0],104);
    // These are the authenticated caller's operands, not a graphics address
    // lookup. Matching an environment pointer alone never grants ownership.
    constexpr unsigned environment=0xade670;
    if (c.r[4].d[0]!=environment || (initializing && c.r[19].d[0]!=environment))
        unsupported("native display caller operands changed");
    const auto counter=c.r[5].w[0];
    if ((first && counter) || (second && counter!=1) ||
        (!initializing && (counter!=ld32(object+32) || std::int32_t(ld32(object+100))<0)))
        unsupported("native display source bank selection changed");
    const auto sp=object_address(c.r[29].d[0],80);
    if (sp<80) unsupported("invalid native display publisher stack");

    model::SurfaceSpec spec{ld16(object+52),ld16(object+54)};
    // This closed owner is the retail 183CFC author, not a generic SDK entry.
    // Z16S and Z16 have identical native precision but distinct legacy aliases.
    if (spec.width!=640 || spec.height!=448 || ld16(object+56)!=1 || ld16(object+58)!=1 ||
        ld16(object+60)!=1 || ld16(object+62)!=58)
        unsupported("native main display source configuration changed");
    switch (ld16(object+60)) {
    case 0:spec.color=model::ColorFormat::rgba8;break;
    case 1:spec.color=model::ColorFormat::rgb8;break;
    case 2:case 10:spec.color=model::ColorFormat::rgba5551;break;
    default:unsupported("unowned native display color format");
    }
    switch (ld16(object+62)) {
    case 48:spec.depth=model::DepthFormat::unsigned32;break;
    case 49:spec.depth=model::DepthFormat::unsigned24;break;
    case 50:case 58:spec.depth=model::DepthFormat::unsigned16;break;
    default:unsupported("unowned native display depth format");
    }
    // The pinned init explicitly requests interlaced field mode. The game
    // dimensions describe an entire authored image; scheduling still owns
    // field timing independently of this resource's extent.
    const model::Scanout scanout{spec.width,spec.height,true,false};
    const auto epoch=scene_source::world_epoch.load(std::memory_order_acquire);
    if (first) owner.initialize(object,epoch,spec,scanout);
    if (!owner.current() || owner.current()->object!=object || owner.current()->epoch!=epoch ||
        owner.current()->spec!=spec || owner.current()->scanout!=scanout)
        unsupported("native display publication has no matching resource lifetime");
    const model::Clear clear{initializing || ld32(object+80)!=0,
        initializing ? 0x80000000u : 0x80000000u|std::uint32_t(ld8(object+84))|
            (std::uint32_t(ld8(object+88))<<8)|(std::uint32_t(ld8(object+92))<<16),0};
    const auto turn=owner.turn(counter,clear,initializing);
    if (!submit(turn)) unsupported("native display publication was not accepted");

    // Exact caller-visible CPU effects of the retired publisher and its two
    // synchronous SDK leaves. Preserve all five stack stores, volatile GPRs,
    // HI/LO and ready-transfer budget without issuing a hardware transaction.
    // The source no longer waits on a DMA channel: command ordering is owned
    // by the native queue, as for the other migrated source authors.
    const auto bank=counter&1u;
    st64(sp-32,c.r[17].d[0]);
    st64(sp-48,c.r[16].d[0]);
    st64(sp-16,caller);
    st64(sp-80,bank);
    st64(sp-64,0x33ef88u);
    st64(sp-64,bank ? 0x33ef98u : 0x33efa8u);
    c.lo.d[0]=bank*40u;c.hi.d[0]=0;
    c.r[2].d[0]=0;c.r[3].d[0]=0x1000a000u;c.r[4].d[0]=257;
    c.r[5].d[0]=0;c.r[6].d[0]=environment+(bank ? 448u : 80u);
    c.budget-=std::int32_t(87u+bank-(ld16(0x8be8b6)==1 ? 3u : 0u));
    c.pc=std::uint32_t(caller);
}

[[noreturn]] inline void retired_continuation() {
    unsupported("retired display SDK continuation has no native publication");
}
}
