#pragma once

#include "ps2/cpu.hpp"
#include "ps2/memory.hpp"
#include "source_memory_revision.hpp"
#include <array>
#include <atomic>
#include <cstring>
#include <span>
#include <unordered_set>

namespace ps2::at1_tim2_transfer {

inline constexpr std::uint64_t kNativeSourceBit=std::uint64_t{1}<<63;

// The authenticated descriptor is the source object's handle, independent of
// render-side texture placement. A descriptor can be reused by the game:
// this identifies the owner, never certifies unchanged bytes or their lifetime.
// The render owner must retain the queued payload and publish a new immutable
// image revision whenever its contents change.
struct SourceIdentity {
    std::uint64_t object{};
    std::uint32_t part{}, bank{}; // image=0, palette=1; selected palette bank
    bool operator==(const SourceIdentity &) const = default;
    bool native() const { return (object&kNativeSourceBit)!=0; }
    bool valid() const {
        if (!object) return !part && !bank;
        const bool owner=native() ? (object&~kNativeSourceBit)!=0 :
            !(object&15u) && object<=kRamSize-320u;
        return owner && part<=1u && bank<=0xffffu && (part || !bank);
    }
    explicit operator bool() const { return object != 0; }
};

inline unsigned transfer_bits(unsigned format) {
    switch (format) {
    case 0x00: return 32; // CT32
    case 0x01: return 24; // CT24
    case 0x02: case 0x0a: return 16; // CT16 / CT16S
    case 0x13: case 0x1b: return 8; // T8 / T8H
    case 0x14: case 0x24: case 0x2c: return 4; // T4 / T4HL / T4HH
    default: return 0;
    }
}

// A source upload is an image value, not a graphics command. The receiver
// copies pixels before returning; a guest pointer cannot retain a revision.
struct Upload {
    SourceIdentity source{};
    std::uint32_t width{},height{},format{};
    std::span<const std::uint8_t> pixels;
    bool valid() const {
        const auto bits=transfer_bits(format);
        const auto bytes=(std::uint64_t(width)*height*bits+7u)/8u;
        return source && source.valid() && width && height && width<=4095 && height<=4095 &&
            bits &&
            bytes==pixels.size() && (!source.part || format==0 || format==1 || format==2 || format==0x0a);
    }
};
using Submit=bool (*)(Cpu &,unsigned,const Upload &);
inline std::atomic<Submit> submit{};

struct SourceHash {
    std::size_t operator()(const SourceIdentity &source) const noexcept {
        auto value=source.object ^ (std::uint64_t(source.part)<<32) ^ source.bank;
        value^=value>>30;value*=0xbf58476d1ce4e5b9ull;
        value^=value>>27;value*=0x94d049bb133111ebull;
        return std::size_t(value^(value>>31));
    }
};
inline std::atomic<std::uint64_t> publication_epoch{1};
// GPU initialization can revoke all resources on another thread. Only the
// epoch crosses that boundary; the producer remains the sole cache writer.
inline void reset_publications() noexcept {
    auto epoch=publication_epoch.load(std::memory_order_relaxed);
    while(epoch && !publication_epoch.compare_exchange_weak(epoch,epoch+1,
        std::memory_order_release,std::memory_order_relaxed)) {}
}
// This producer cache records successful native publications, never physical
// placement. Reads allocate nothing and do not examine the source pixels.
// RAM replacement discards the cache, so the next real consumer republishes
// its restored source. Previously queued consumers retain immutable payloads.
inline auto &publications() {
    static std::unordered_set<SourceIdentity,SourceHash> values;
    static const void *ram{};
    static std::uint64_t generation{},renderer_epoch{};
    const auto epoch=publication_epoch.load(std::memory_order_acquire);
    if(ram!=PS2_RAM || generation!=source_memory_revision::ram_generation || renderer_epoch!=epoch) {
        values.clear();ram=PS2_RAM;generation=source_memory_revision::ram_generation;
        renderer_epoch=epoch;
    }
    return values;
}
inline bool published(SourceIdentity source) {
    return source_memory_revision::ram_generation && publication_epoch.load(std::memory_order_acquire) &&
        publications().contains(source);
}
inline bool publish(Cpu &c,unsigned display,const Upload &value) {
    const auto consume=submit.load(std::memory_order_acquire);
    const auto epoch=publication_epoch.load(std::memory_order_acquire);
    if(!value.valid() || !consume || !consume(c,display,value))return false;
    auto &values=publications();
    if(source_memory_revision::ram_generation && epoch && epoch==publication_epoch.load(std::memory_order_acquire))
        values.insert(value.source);
    return true;
}
inline void invalidate(std::uint64_t object,unsigned part=2) {
    auto &values=publications();
    std::erase_if(values,[=](const auto &source) {
        return (!object || source.object==object) && (part>1 || source.part==part);
    });
}
// The texture-manager table owns descriptor sources only. A table reset must
// not revoke independently owned HiP images which the renderer keeps alive.
// RAM/device replacement still revokes all families through their epochs.
inline void invalidate_descriptors() {
    std::erase_if(publications(),[](const auto &source) {return !source.native();});
}
// Retire every image/palette bank for an authored descriptor. Zero is the
// texture-manager table reset. Already recorded consumers retain their leases.
using Retire=void (*)(Cpu &,std::uint64_t);
inline std::atomic<Retire> retire{};

} // namespace ps2::at1_tim2_transfer
