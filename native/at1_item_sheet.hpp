#pragma once
#include "ps2/memory.hpp"
#include <algorithm>
#include <array>

namespace ps2::at1_item_sheet {
// The Page legend is decoration in the inventory detail panel. Its Triangle
// art is also used elsewhere: identify the retail widget, not just its atlas.
inline constexpr unsigned page_sprite=0x4134a8;
struct PageHint {
    unsigned widget{},owner{},row{};
    explicit operator bool() const noexcept {return widget!=0;}
};
inline PageHint page_hint(std::uint64_t sp) {
    if(sp<0x100000 || sp>kRamSize-2440 || (sp&15))return {};
    const auto stack=unsigned(sp);
    if(ld64(stack+48)!=0x114a70 || ld64(stack+80)!=0x118b90 ||
       ld64(stack+2312)!=0x1163f4 || ld64(stack+2352)!=0x11907c ||
       ld64(stack+2368)!=0x11e4e8 || ld64(stack+2400)!=0x11e430 ||
       ld64(stack+2432)!=0x2c6368 || ld32(0x2c6360)!=0x0c0478f5)return {};
    const auto owner=ld64(stack+2320);
    if(owner<0x100000 || owner>kRamSize-12 || (owner&3) || ld64(stack+2384)!=owner)return {};
    // The item sheet tables at 890ee0, 890f20, 890f30 and 890f40 share this slot.
    constexpr std::array sheets{0x421920u,0x422340u,0x422a60u,0x423b70u,0x4245f0u,0x4249e0u,
                                0x425730u,0x425b80u,0x426420u,0x4268d0u};
    const auto list=ld32(unsigned(owner));
    if(std::find(sheets.begin(),sheets.end(),list)==sheets.end() || ld32(list)!=0x4111e0)return {};
    const auto widget=list+8*48;
    const unsigned row=list>=0x423b70 && list<=0x4249e0 ? 153:10;
    if(ld64(stack+40)!=widget || ld32(widget)!=page_sprite || ld16(widget+4)!=247 ||
       ld16(widget+6)!=row || ld32(widget+8)!=0 || ld32(widget+12)!=0)return {};
    return {widget,unsigned(owner),row};
}
} // namespace ps2::at1_item_sheet
