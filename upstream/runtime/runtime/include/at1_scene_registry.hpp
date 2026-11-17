#pragma once
// Live scene actor registry query. Original registration/destruction remain the
// owners of the guest table; no copied index or persistent native cache exists.
#include "ps2/memory.hpp"
#include <array>

namespace ps2::at1_scene_registry {
inline bool query(Cpu &c, unsigned key_offset) {
    if (g_watch_on || c.budget < 0 || (key_offset != 8 && key_offset != 186)) return false;
    constexpr std::array<std::uint32_t,18> id_code{
        0x0000702du,0x3c0f00d1u,0x25ed1e20u,0x000e7880u,0x01ed7821u,0x8de20000u,
        0x50400005u,0x25ce0001u,0x844f0008u,0x11e40006u,0x00000000u,0x25ce0001u,
        0x29cf001eu,0x15e0fff6u,0x000e7880u,0x0000102du,0x03e00008u,0x00000000u,
    }, secondary_code{
        0x0000702du,0x3c0f00d1u,0x25ed1e20u,0x000e7880u,0x01ed7821u,0x8de20000u,
        0x50400005u,0x25ce0001u,0x844f00bau,0x11e40006u,0x00000000u,0x25ce0001u,
        0x29cf001eu,0x15e0fff6u,0x000e7880u,0x0000102du,0x03e00008u,0x00000000u,
    };
    const auto &code = key_offset == 8 ? id_code : secondary_code;
    const unsigned pc = key_offset == 8 ? 0x1af104 : 0x1af14c;
    for (unsigned i=0; i<code.size(); ++i)
        if (load<std::uint32_t>(PS2_RAM+pc+i*4) != code[i]) return false;
    constexpr unsigned table = 0xd11e20, count = 30;
    unsigned cost=4, index=0, found=0;
    std::int64_t key=0;
    for (; index<count; ++index) {
        const auto pointer=load<std::uint32_t>(PS2_RAM+table+index*4);
        cost += 4;
        if (pointer) {
            // Reject aliases/devices and inaccessible IDs before any CPU commit.
            if (pointer<0x100000 || pointer>kRamSize-key_offset-2 || (pointer&1)) return false;
            key=load<std::int16_t>(PS2_RAM+pointer+key_offset);
            cost += 3;
            if (static_cast<std::uint64_t>(key)==c.r[4].d[0]) { found=pointer; break; }
            ++cost;
        }
        cost += 3;
    }
    cost += found ? 2 : 3;
    if (unsigned(c.budget)<cost) return false;
    c.r[2].sd[0]=std::int32_t(found);
    c.r[13].sd[0]=table;
    c.r[14].sd[0]=index;
    c.r[15].sd[0]=found ? key : count*4;
    c.budget-=int(cost);
    c.pc=c.r[31].w[0];
    return true;
}
}
