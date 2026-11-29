#pragma once

#include "ps2/cpu.hpp"
#include "ps2/memory.hpp"
#include <array>
#include <cstring>

namespace ps2::at1_tim2_transfer {

// Two normal STRs from the deferred retail TIM2 upload SDK. Keep each
// completion and the incomplete PATH3 IMAGE visible at its original time.
struct Setup {
    std::uint64_t buf{}, rect{};
    unsigned qwc{}, reserved{};
    bool valid() const {
        return !reserved && !(buf & ~0x3f3f3fff00000000ull) &&
            ((qwc==64 && rect==(16ull|(16ull<<32)) && (buf>>48)==1) ||
             (qwc==2048 && rect==(256ull|(128ull<<32)) && (buf>>48)==0x1304));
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
    Scope(const Cpu &c,bool palette) {
        if (active) return;
        const auto desc=c.r[16].w[0], header=c.r[4].w[0], pixels=c.r[5].w[0];
        const auto count=palette ? 64u : 2048u;
        const auto in_ram=[](unsigned p,unsigned bytes) { return p && !(p&15u) && p<=kRamSize-bytes; };
        if (!in_ram(desc,320) || !in_ram(pixels,count*16) || header!=desc+(palette ? 208u : 112u) ||
            pixels!=ld32(desc+(palette ? 100u : 96u)) || ld16(desc+82)!=1 ||
            ld16(desc+8)!=19 || ld16(desc+10)!=0 || ld16(desc+22)!=256 || ld16(desc+24)!=128)
            return;
        const Setup setup{ld64(header+16),ld64(header+48),count};
        if (!setup.valid()) return;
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
