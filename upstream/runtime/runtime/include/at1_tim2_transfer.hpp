#pragma once

#include "ps2/cpu.hpp"
#include "ps2/memory.hpp"
#include <array>
#include <cstring>

namespace ps2::at1_tim2_transfer {

enum class Source { deferred, texture_manager };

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

// Two normal STRs from the deferred retail TIM2 upload SDK. Keep each
// completion and the incomplete PATH3 IMAGE visible at its original time.
struct Setup {
    std::uint64_t buf{}, rect{};
    unsigned qwc{}, reserved{};
    bool valid() const {
        if (reserved || (buf & ~0x3f3f3fff00000000ull) || (rect & ~0xfff00000fffull) ||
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
static_assert(sizeof(Setup)==24);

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
    Scope(const Cpu &c,bool palette,Source source=Source::deferred) {
        if (active) return;
        const auto ram=[](unsigned address) {return ram_address::offset(address);};
        const auto in_ram=[](unsigned at,unsigned bytes) {
            return at && !(at&15u) && bytes<=kRamSize && at<=kRamSize-bytes;
        };
        const auto desc=ram(c.r[16].w[0]),header=ram(c.r[4].w[0]),pixels=ram(c.r[5].w[0]);
        const bool manager=source==Source::texture_manager;
        if (!in_ram(desc,320) || header!=desc+(palette ? 208u : 112u) || ld16(desc+82)!=1) return;
        const auto count=unsigned(ld64(header+80)&0x7fffu);
        const Setup setup{ld64(header+16),ld64(header+48),count};
        const auto format=ld16(desc+(palette ? 10u : 8u));
        if (!setup.valid() || setup.buf>>56!=format || !in_ram(pixels,count*16)) return;
        if (!palette && (unsigned(setup.rect&0xfffu)!=ld16(desc+22) ||
                         unsigned((setup.rect>>32)&0xfffu)!=ld16(desc+24))) return;
        // CLUT uploads carry color samples, not indexed image samples.
        if (palette && format!=0 && format!=1 && format!=2 && format!=0x0a) return;
        std::uint64_t expected_pixels=ram(ld32(desc+(palette ? 100u : 96u)));
        if (manager) {
            constexpr unsigned descriptors=0xadeae0,stride=320;
            const auto texture=c.r[palette ? 18 : 17].w[0];
            if (texture>(kRamSize-descriptors-stride)/stride || desc!=descriptors+texture*stride ||
                c.r[31].w[0]!=(palette ? 0x10cf14u : 0x10cd58u) ||
                ld32(desc+(palette ? 4u : 0u))!=((setup.buf>>32)&0x3fff)) return;
            // The authenticated manager delay slot has already applied its
            // selected CLUT bank stride to a1. Preserve that exact selection.
            if (palette) {
                const auto bank_bytes=c.r[14].w[0];
                if (bank_bytes<count*16 || (bank_bytes&15u)) return;
                expected_pixels+=std::uint64_t(ld16(desc+304))*bank_bytes;
            }
        }
        if (expected_pixels!=pixels) return;
        const auto expected=setup.wire();
        if (std::memcmp(PS2_RAM+header,expected.data(),sizeof expected)) return;
        owner_={setup,header,pixels};
        active=&owner_;
        armed_=true;
    }
    ~Scope() { if (armed_) active=nullptr; }
    Scope(const Scope &)=delete;
    Scope &operator=(const Scope &)=delete;
};

}
