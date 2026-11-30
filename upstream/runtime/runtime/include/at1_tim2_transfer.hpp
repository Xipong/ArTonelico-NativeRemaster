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

// One IMAGE tag owns at most 0x7fff quadwords. Its actual byte count is
// checked against the active setup again at the transfer and render owners.
inline bool valid_payload(unsigned bytes) {
    return bytes && !(bytes&15u) && bytes<=0x7fffu*16;
}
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

// Two normal STRs from the deferred retail TIM2 upload SDK. Keep each
// completion and the incomplete PATH3 IMAGE visible at its original time.
struct Setup {
    std::uint64_t buf{}, rect{};
    unsigned qwc{}, reserved{};
    SourceIdentity source{};
    bool valid() const {
        if (reserved || !source.valid() || source.native() || (buf & ~0x3f3f3fff00000000ull) || (rect & ~0xfff00000fffull) ||
            !valid_payload(qwc*16) || qwc>0x7fffu) return false;
        const auto width=unsigned(rect&0xfffu),height=unsigned((rect>>32)&0xfffu);
        const auto pitch=unsigned((buf>>48)&0x3fu)*64;
        const auto bits=transfer_bits(unsigned(buf>>56));
        return width && height && bits && pitch>=width &&
            (std::uint64_t(width)*height*bits+127)/128==qwc;
    }
    auto wire() const {
        const auto q=[](std::uint64_t lo,std::uint64_t hi) { Reg128 v{}; v.d[0]=lo; v.d[1]=hi; return v; };
        return std::array{q(0x1000000000000004ull,0xe),q(buf,0x50),q(0,0x51),
                          q(rect,0x52),q(0,0x53),q((2ull<<58)|0x8000u|qwc,0)};
    }
};
static_assert(sizeof(Setup)==40);

struct Owner {
    Setup setup;
    unsigned descriptor_packet{}, pixels{};
    bool header_sent{};
};
inline thread_local Owner *active;

class Scope {
    Owner owner_{};
    bool armed_{};
public:
    Scope(const Cpu &c,bool palette) {
        if (active) return;
        const auto ram=[](unsigned address) {return ram_address::offset(address);};
        const auto in_ram=[](unsigned at,unsigned bytes) {
            return at && !(at&15u) && bytes<=kRamSize && at<=kRamSize-bytes;
        };
        const auto desc=ram(c.r[16].w[0]),header=ram(c.r[4].w[0]),pixels=ram(c.r[5].w[0]);
        if (!in_ram(desc,320) || header!=desc+(palette ? 208u : 112u) || ld16(desc+82)!=1) return;
        const auto count=unsigned(ld64(header+80)&0x7fffu);
        const Setup setup{ld64(header+16),ld64(header+48),count};
        const auto format=ld16(desc+(palette ? 10u : 8u));
        if (!setup.valid() || setup.buf>>56!=format || !in_ram(pixels,count*16)) return;
        if (!palette && (unsigned(setup.rect&0xfffu)!=ld16(desc+22) ||
                         unsigned((setup.rect>>32)&0xfffu)!=ld16(desc+24))) return;
        // CLUT uploads carry color samples, not indexed image samples.
        if (palette && format!=0 && format!=1 && format!=2 && format!=0x0a) return;
        const auto expected_pixels=ram(ld32(desc+(palette ? 100u : 96u)));
        if (expected_pixels!=pixels) return;
        const auto expected=setup.wire();
        if (std::memcmp(PS2_RAM+header,expected.data(),sizeof expected)) return;
        owner_={setup,header,pixels};
        owner_.setup.source={desc,unsigned(palette),0};
        active=&owner_;
        armed_=true;
    }
    ~Scope() { if (armed_) active=nullptr; }
    Scope(const Scope &)=delete;
    Scope &operator=(const Scope &)=delete;
};

}
