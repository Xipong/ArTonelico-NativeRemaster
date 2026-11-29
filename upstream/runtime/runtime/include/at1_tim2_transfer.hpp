#pragma once

#include "ps2/cpu.hpp"
#include "ps2/memory.hpp"
#include <array>
#include <cstring>

namespace ps2::at1_tim2_transfer {

enum class Source { deferred, texture_manager };

inline constexpr unsigned moyou_texture=63;
inline constexpr unsigned moyou_descriptor=0xadeae0+320*moyou_texture;
inline constexpr unsigned moyou_registry=0x40f458, moyou_path=0x94bc60;
inline constexpr char moyou_name[]="res/TIM/status/MOYOU.tim";
inline constexpr unsigned moyou_image_qwc=1024, moyou_palette_qwc=2;
inline constexpr unsigned battle_texture=785;
inline constexpr unsigned battle_descriptor=0xadeae0+320*battle_texture;
inline constexpr unsigned battle_registry=0x49c370, battle_path=0x951470;
inline constexpr char battle_name[]="res/TIM/battle/AT_BATTLE.tm2";

inline bool valid_payload(unsigned bytes) {
    return bytes==moyou_palette_qwc*16 || bytes==64*16 ||
           bytes==moyou_image_qwc*16 || bytes==2048*16;
}

// Two normal STRs from the deferred retail TIM2 upload SDK. Keep each
// completion and the incomplete PATH3 IMAGE visible at its original time.
struct Setup {
    std::uint64_t buf{}, rect{};
    unsigned qwc{}, reserved{};
    bool valid() const {
        return !reserved && !(buf & ~0x3f3f3fff00000000ull) &&
            ((qwc==64 && rect==(16ull|(16ull<<32)) && (buf>>48)==1) ||
             (qwc==2048 && rect==(256ull|(128ull<<32)) && ((buf>>48)==0x1304 || (buf>>48)==0x1b04)) ||
             (qwc==moyou_image_qwc && rect==(256ull|(128ull<<32)) && (buf>>48)==0x2404) ||
             (qwc==moyou_palette_qwc && rect==(8ull|(2ull<<32)) && (buf>>48)==0x0201));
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
        const auto desc=c.r[16].w[0], header=c.r[4].w[0], pixels=c.r[5].w[0];
        const bool manager=source==Source::texture_manager;
        const bool moyou=manager && desc==moyou_descriptor;
        const bool battle=manager && desc==battle_descriptor;
        if (manager && !moyou && !battle) return;
        const auto count=moyou ? (palette ? moyou_palette_qwc : moyou_image_qwc) : (palette ? 64u : 2048u);
        const auto in_ram=[](unsigned p,unsigned bytes) { return p && !(p&15u) && p<=kRamSize-bytes; };
        if (!in_ram(desc,320) || !in_ram(pixels,count*16) || header!=desc+(palette ? 208u : 112u) ||
            pixels!=ld32(desc+(palette ? 100u : 96u)) || ld16(desc+82)!=1 ||
            ld16(desc+10)!=(moyou ? 2 : 0) || ld16(desc+22)!=256 || ld16(desc+24)!=128)
            return;
        const auto format=ld16(desc+8);
        if (format!=(moyou ? 0x24 : 0x13) && !(battle && format==0x1b)) return;
        const Setup setup{ld64(header+16),ld64(header+48),count};
        if (!setup.valid() || (!palette && setup.buf>>56!=format)) return;
        if (manager) {
            const auto stack=c.r[29].w[0];
            const auto texture=moyou ? moyou_texture : battle_texture;
            const auto registry=moyou ? moyou_registry : battle_registry;
            const auto pathname=moyou ? moyou_path : battle_path;
            const auto *name=moyou ? moyou_name : battle_name;
            const auto name_size=moyou ? sizeof moyou_name : sizeof battle_name;
            const auto caller=moyou ? (palette ? 0x1148e8u : 0x1148a0u) : (palette ? 0x115b38u : 0x115af0u);
            // These callers published the first CLUT bank. Other selectors
            // retain the original manager's offset calculation and SDK path.
            if (c.r[palette ? 18 : 17].w[0]!=texture ||
                c.r[31].w[0]!=(palette ? 0x10cf14u : 0x10cd58u) ||
                !in_ram(stack,48) || ld32(stack+(palette ? 24u : 32u))!=caller ||
                ld32(registry)!=texture || ld32(registry+4)!=0x636301 || ld32(registry+8)!=pathname ||
                std::memcmp(PS2_RAM+pathname,name,name_size) || std::memcmp(PS2_RAM+desc+40,name,name_size) ||
                ld16(desc+14)!=4 || ld16(desc+16)!=1 || ld16(desc+304) || ld16(desc+306) ||
                ld32(desc+(palette ? 4u : 0u))!=((setup.buf>>32)&0x3fff))
                return;
        }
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
