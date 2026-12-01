#pragma once
#include "at1_screen_source.hpp"
#include "ps2/cpu.hpp"
#include "ps2/memory.hpp"
#include <stdexcept>

namespace ps2::screen_fade {
// The source has already evaluated its fade, color and rectangle. Capture
// those values before any transport allocation; every fade uses this owner.
inline screen_source::Draw values(const Cpu &cpu) {
    const auto sp=cpu.r[29].w[0];
    if(!sp || sp>kRamSize-80)throw std::logic_error("invalid source fade stack");
    screen_source::Draw draw;
    draw.count=2;draw.blend=true;draw.fixed_uv=false;
    std::uint32_t color=0;
    for(unsigned i=0;i<4;++i)color|=(ld32(sp+32+4*i)&255u)<<(8*i);
    for(unsigned i=0;i<2;++i)draw.vertices[i]={ld32(sp+16*i)&65535u,
        ld32(sp+16*i+4)&65535u,ld32(sp+16*i+8),color};
    using V=scene_source::WorldMaterialValues;
    draw.material.fields=V::primitive|V::color;
    draw.material.primitive_value=0x46;
    draw.material.color_value=(0x3f800000ull<<32)|color;
    return draw;
}
inline void publish(Cpu &cpu) {
    const auto send=screen_source::submit.load(std::memory_order_acquire);
    if(!send || !send(cpu,values(cpu)))throw std::runtime_error("source fade publication failed");
}
}
