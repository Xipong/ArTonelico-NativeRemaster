#pragma once

#include "ps2/cpu.hpp"
#include "ps2/memory.hpp"
#include <array>
#include <atomic>
#include <cstring>
#include <span>

namespace ps2::at1_tim2_transfer {

inline constexpr std::uint64_t kNativeSourceBit=std::uint64_t{1}<<63;

// The authenticated descriptor is the source object's handle, independent of
// its current GS upload destination. A descriptor can be reused by the game:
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
// block and pitch (in texels) describe only the remaining address-based
// consumers at the compatibility boundary and never identify the resource.
struct Upload {
    SourceIdentity source{};
    std::uint32_t width{},height{},format{};
    std::uint32_t block{},pitch{};
    std::span<const std::uint8_t> pixels;
    // Native source owners publish no emulated address or placement. The
    // default retains the manager's temporary address-consumer boundary.
    bool placement{true};
    bool valid() const {
        const auto bits=transfer_bits(format);
        const auto bytes=(std::uint64_t(width)*height*bits+7u)/8u;
        return source && source.valid() && width && height && width<=4095 && height<=4095 &&
            bits && (placement ? !source.native() && block<0x4000 && pitch && !(pitch&63u) &&
                pitch<=4032 && width<=pitch : source.native()) &&
            bytes==pixels.size() && (!source.part || format==0 || format==1 || format==2 || format==0x0a);
    }
};
using Submit=bool (*)(Cpu &,unsigned,const Upload &);
inline std::atomic<Submit> submit{};
// Retire every image/palette bank for an authored descriptor. Zero is the
// texture-manager table reset. Already recorded consumers retain their leases.
using Retire=void (*)(Cpu &,std::uint64_t);
inline std::atomic<Retire> retire{};

} // namespace ps2::at1_tim2_transfer
