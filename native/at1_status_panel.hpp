#pragma once
#include "ps2/cpu.hpp"
#include "ps2/memory.hpp"

namespace ps2::at1_status_panel {
// 2c18ec selects a live panel. 2c09b0 draws the descriptor array copied
// to panel+212, using panel+52/+56 as its animated origin. A matching
// static sprite, text pointer, or copied widget alone is not this owner.
inline unsigned list(const Cpu &c,unsigned sp,unsigned widget) {
    if((sp&15u) || sp<0x100000 || sp>kRamSize-2408 || widget<0x100000 || widget>kRamSize-48 ||
       ld32(sp+2256)!=0x2c09b8 || ld32(sp+2216)!=0x1163f4 || ld32(sp+2384)!=0x2c18f4 ||
       ld32(0x2c09b0)!=0x0c0458ec || ld32(0x2c18ec)!=0x0c0b0189)return 0;
    const auto panel=ld32(sp+2232);
    if((panel&3) || panel<0x100000 || panel>kRamSize-212 || ld32(sp+2400)!=panel ||
       widget<panel+212 || (widget-panel-212)%48 ||
       ld32(panel+52)!=c.r[22].d[0] || ld32(panel+56)!=c.r[30].d[0])return 0;
    return panel+212;
}
}
