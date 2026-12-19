#pragma once

#include <bit>
#include <cstring>
#include <tuple>

#include "ps2/cpu.hpp"

namespace vu0_fixture {

// Two unrelated, nonzero guest register states with the architectural
// constants VF0 and VI0 still intact. Nothing in these native producers
// should consume an incoming VU value just because it happened to be zero.
inline ps2::Vu0Regs unrelated(bool alternate) {
    ps2::Vu0Regs value{};
    const float sign=alternate ? -1.f : 1.f;
    const auto bits=[&](unsigned i){return std::bit_cast<unsigned>(sign*float(i+1)*.125f);};
    value.vf[0].w[3]=0x3f800000u;
    for(unsigned i=1;i<32;++i)for(unsigned j=0;j<4;++j)value.vf[i].w[j]=bits(4*i+j);
    for(unsigned j=0;j<4;++j)value.acc.w[j]=bits(128+j);
    for(unsigned i=1;i<16;++i)value.vi[i]=std::uint16_t((alternate ? 0x8100u:0x1240u)+17*i);
    value.q=bits(140);value.p=bits(141);value.i=bits(142);
    value.r=0x3f800123u+(alternate ? 71u:0u);
    value.mac=alternate ? 0x44u:0x33u;
    value.status=alternate ? 0x12u:0x21u;
    value.clip=alternate ? 0x432100u:0x123400u;
    value.cmsar0=alternate ? 64u:32u;
    value.tpc=alternate ? 120u:16u;
    return value;
}

inline bool unchanged(const ps2::Vu0Regs &before,const ps2::Vu0Regs &after) {
    const auto control=[](const ps2::Vu0Regs &v){
        return std::tie(v.q,v.p,v.i,v.r,v.mac,v.status,v.clip,v.cmsar0,v.tpc);
    };
    return !std::memcmp(before.vf,after.vf,sizeof before.vf) &&
           !std::memcmp(before.acc.w,after.acc.w,sizeof before.acc.w) &&
           !std::memcmp(before.vi,after.vi,sizeof before.vi) && control(before)==control(after);
}

}
