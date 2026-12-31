#pragma once
#include "ps2/memory.hpp"
#include <algorithm>
#include <array>
#include <optional>

namespace ps2::at1_item_sheet {
// The Page legend is decoration in the inventory detail panel. Its Triangle
// art is also used elsewhere: identify the retail widget, not just its atlas.
inline constexpr unsigned page_sprite=0x4134a8; // Triangle button
inline constexpr unsigned page_caption_sprite=0x41386c;
struct PageHint {
    unsigned widget{},owner{},row{};
    std::optional<unsigned> collection_page;
    explicit operator bool() const noexcept {return widget!=0;}
};
// The sprite and page counter share this exact retail item-sheet list.
inline PageHint page_sheet(std::uint64_t sp,bool include_collection=false) {
    if(sp<0x100000 || sp>kRamSize-2440 || (sp&15))return {};
    const auto stack=unsigned(sp);
    if(ld64(stack+48)!=0x114a70 || ld64(stack+80)!=0x118b90 ||
       ld64(stack+2312)!=0x1163f4 || ld64(stack+2352)!=0x11907c ||
       ld64(stack+2368)!=0x11e4e8 || ld64(stack+2400)!=0x11e430)return {};
    const auto caller=ld64(stack+2432);
    const bool collection=include_collection && caller==0x2c7dc8;
    if((!collection && caller!=0x2c6368) || ld32(unsigned(caller)-8)!=0x0c0478f5)return {};
    const auto owner=ld64(stack+2320);
    if(owner<0x100000 || owner>kRamSize-12 || (owner&3) || ld64(stack+2384)!=owner)return {};
    // The item sheet tables at 890ee0, 890f20, 890f30 and 890f40 share this slot.
    constexpr std::array sheets{0x421920u,0x422340u,0x422a60u,0x423b70u,0x4245f0u,0x4249e0u,
                                0x425730u,0x425b80u,0x426420u,0x4268d0u};
    const auto list=ld32(unsigned(owner));
    if(std::find(sheets.begin(),sheets.end(),list)==sheets.end() || ld32(list)!=0x4111e0)return {};
    // Collection selects the same sheet by category/page (2c8024) and
    // keeps its active list at +70. Other inventory callers stay excluded.
    std::optional<unsigned> collection_page;
    bool single_page=false;
    if(collection) {
        if(owner>kRamSize-0x74 || ld32(unsigned(owner)+0x70)!=list)return {};
        const auto category=ld32(unsigned(owner)+0x64),page=ld32(unsigned(owner)+0x6c);
        if(category>=3 || page>=4)return {};
        const auto pages=ld32(0x890f50+category*4);
        if(page>=pages || ld32(0x890f20+category*16+page*4)!=list)return {};
        single_page=pages==1;
        collection_page=page;
    }
    const auto widget=list+8*48;
    const unsigned row=list>=0x423b70 && list<=0x4249e0 ? 153:10;
    // The collection suppresses the navigation button, not the counter,
    // when the current sheet has no other page to switch to.
    const auto button=ld32(widget+8);
    if(ld32(widget)!=page_sprite || ld16(widget+4)!=247 ||
       ld16(widget+6)!=row || (button && !(single_page && button==0xffff)) || ld32(widget+12)!=0)return {};
    return {widget,unsigned(owner),row,collection_page};
}
inline PageHint page_hint(std::uint64_t sp) {
    const auto sheet=page_sheet(sp);
    return sheet && ld64(unsigned(sp)+40)==sheet.widget ? sheet : PageHint{};
}
inline std::optional<int> page_counter_left(std::uint64_t sp,unsigned widget) {
    const auto sheet=page_sheet(sp,true);
    if(!sheet || widget+4*48!=sheet.widget || ld64(unsigned(sp)+40)!=widget)return {};
    const unsigned y=sheet.row+7;
    const auto digit=widget+48;
    const auto sprite=ld32(digit);
    // Collection pages 3 and 4 share one list. The producer selects
    // successive digits at 2c79f8/2c7b30 without moving the counter.
    const auto index=ld32(digit+8);
    if(sheet.collection_page) {
        if(index>1 || sprite+20*index!=0x413894+20*(*sheet.collection_page))return {};
    } else if(index)return {};
    if(ld32(widget)!=page_caption_sprite || ld16(widget+4)!=165 || ld16(widget+6)!=y ||
       ld32(widget+8) || ld32(widget+12) || ld32(digit+4)!=(y<<16|209u) ||
       ld32(digit+12) ||
       (sprite!=0x413894 && sprite!=0x4138a8 && sprite!=0x4138bc && sprite!=0x4138d0))return {};
    return std::int16_t(ld16(digit+4));
}
} // namespace ps2::at1_item_sheet
