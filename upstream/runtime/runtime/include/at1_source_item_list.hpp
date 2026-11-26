#pragma once
#include "at1_pointer.hpp"
#include "at1_source_ram_view.hpp"
#include <algorithm>
#include <cstdint>
#include <span>

// The retail 142xxx list is shared by Items and Recipe. Decode that source
// format once; each adapter still owns its allocation, stage, presentation
// receipt and original setter/selected-ID consumer. Nothing here writes RAM
// or authorizes an action from a source address alone.
namespace at1::source_ui::item_list {
using Ram = std::span<const std::uint8_t>;
using Rect = ps2::at1_pointer::Rect;
inline int s16(SourceRamView ram, unsigned p) {
    return static_cast<std::int16_t>(ram.u16(p));
}

inline bool row_record(SourceRamView ram, unsigned table, unsigned highlight, unsigned row) {
    const auto a=table+(highlight+row)*48;
    if (!ram.range(a,48)) return false;
    const auto atlas=ram.u32(a);
    // 142338 writes -1 for a hidden highlight or 0 for the selected one.
    // 117d6c uses +8 as an atlas-record index, so other values invalidate
    // the presented geometry in BOTH consumers, including pending input.
    const int subframe=s16(ram,a+8);
    return (subframe==-1 || subframe==0) && s16(ram,a+12)==25 &&
        s16(ram,a+4)==-7 && s16(ram,a+6)==18+24*int(row) &&
        ram.u32(a+16)==273 && ram.u32(a+20)==20 &&
        (atlas==0x411480 || atlas==0x4114d0 || atlas==0x411520) && ram.range(atlas,60) &&
        s16(ram,atlas+12)==20 && s16(ram,atlas+16)==0 && s16(ram,atlas+18)==0;
}

// Both adapter snapshots expose these source-owned fields. Their binding and
// category fields deliberately stay outside this shared decoder.
template<class Snapshot>
bool read(Ram bytes, unsigned list, Snapshot &s, bool allow_empty=false) {
    const SourceRamView ram(bytes);
    if (!ram.range(list,21552+566*2)) return false;
    const auto g=list+16;
    s.mode=s16(ram,list+4); s.count=s16(ram,list+21550);
    if ((s.mode!=3 && s.mode!=4) || s.count<0 || (!allow_empty && s.count==0) || s.count>566) return false;
    const unsigned table=s.mode==3?0x4207b0:0x41f070;
    const unsigned stride=s.mode==3?4:5, highlight=s.mode==3?46:56;
    if (!ram.range(table,(highlight+10)*48) || ram.u32(g)!=table || ram.u32(g+12)!=10 ||
        ram.u32(g+16)!=4 || ram.u32(g+20)!=stride || ram.u32(g+24)!=unsigned(s.count) ||
        ram.u32(g+28)!=unsigned(s16(ram,list+6)) || ram.u32(g+28)<1 ||
        ram.u32(g+28)>unsigned((20416-2304)/(std::max(s.count,1)*8)) || ram.u32(g+32)!=unsigned(s.mode) ||
        ram.u32(g+36)!=list+2304 || ram.u32(g+40)!=6 || ram.u32(g+44)!=highlight ||
        s16(ram,g+1082)!=s.count || s16(ram,g+1084)!=1 || s16(ram,g+1086)!=0 ||
        s16(ram,g+1090)!=std::min(s.count,10)) return false;
    s.scroll=s16(ram,g+1092); s.selected=s16(ram,g+1088);
    if (s.scroll<0 || s.scroll>std::max(0,s.count-10) || ram.u32(g+2144)!=unsigned(s.scroll) ||
        (s.count==0 ? (s.selected!=0 || s.scroll!=0) :
         (s.selected<s.scroll || s.selected>=std::min(s.count,s.scroll+10)))) return false;
    s.visible=std::min(10,s.count-s.scroll);
    s.selector_flags=ram.u16(g+1094);
    // A transient/faded list must not retain the settled list's input surface.
    if (!(s.selector_flags&0x100) || s16(ram,g+2172)!=0 || bytes[g+2185]!=1 ||
        bytes[g+2212]!=128 || bytes[g+2214]!=0 || s16(ram,g+2252)!=0 ||
        s16(ram,g+2260)!=0 || s16(ram,g+2262)!=0) return false;
    const unsigned x=ram.u32(g+2228), y=ram.u32(g+2232);
    if ((x&15) || (y&15) || x<1728*16 || x>(1728+640)*16 ||
        y<1824*16 || y>(1824+448)*16) return false;
    s.layout={table,x,y,ram.u16(list),ram.u16(list+2),ram.u16(list+6),highlight};
    for (int i=0;i<s.visible;++i)
        if (!row_record(ram,table,highlight,i)) return false;
    if (s.count==0 && !std::all_of(bytes.begin()+g+58,bytes.begin()+g+58+1024,[](auto v){return v==0;})) return false;
    std::copy_n(bytes.begin()+list+2304,s.count*8*ram.u32(g+28),s.customization.begin());
    for (int i=0;i<s.count;++i) {
        s.ids[i]=s16(ram,list+20416+2*i);
        s.eligibility[i]=s16(ram,list+21552+2*i);
        s.flags[i]=bytes[g+58+i];
        // Sentinel 566 is neither an ordinary item nor an ordinary recipe.
        if (s.ids[i]<0 || s.ids[i]>=566 || s.flags[i]!=(s.eligibility[i]?3:1)) return false;
    }
    return true;
}

template<class Snapshot>
bool same_state(const Snapshot &a, const Snapshot &b) {
    return a.mode==b.mode && a.count==b.count && a.scroll==b.scroll &&
        a.visible==b.visible && a.selector_flags==b.selector_flags && a.ids==b.ids &&
        a.eligibility==b.eligibility && a.flags==b.flags && a.layout==b.layout &&
        a.customization==b.customization;
}

template<class Snapshot>
bool rectangle(Ram bytes, const Snapshot &s, unsigned row, Rect &out) {
    const SourceRamView ram(bytes);
    if (row>=unsigned(s.visible) || !row_record(ram,s.layout[0],s.layout[6],row)) return false;
    const auto a=s.layout[0]+(s.layout[6]+row)*48;
    const int x=int(s.layout[1]/16)-1728+s16(ram,a+4);
    const int y=int(s.layout[2]/16)-1824+s16(ram,a+6);
    if (x<0 || y<0 || x+273>640 || y+20>448) return false;
    out={x,y,x+273,y+20};
    return true;
}

// Capture the actual 117e68 type25 draw after the shared list writer. The
// source list records only predict the other visible rows after this witness;
// they do not substitute for an emitted selected highlight.
template<class Snapshot>
bool rendered_row(Ram bytes, const Snapshot &s, unsigned widget, unsigned pc,
                  unsigned stack, unsigned sprite, unsigned &row, Rect &rect) {
    const SourceRamView ram(bytes);
    if (pc!=0x117e68 || !ram.range(stack,2288) ||
        ram.u32(stack+2216)!=0x1163f4 || ram.u32(stack+2232)!=widget ||
        ram.u32(stack+2256)!=0x1425fc) return false;
    const auto first=s.layout[0]+s.layout[6]*48;
    if (sprite<first || (sprite-first)%48) return false;
    row=(sprite-first)/48;
    if (!rectangle(bytes,s,row,rect) || s16(ram,sprite+8)!=0) return false;
    const auto primitive=stack+1696;
    if (ram.u32(primitive+24)!=ram.u32(sprite) || ram.u32(primitive+8)!=273*16 ||
        (ram.u32(primitive+28)&7)!=5 || s16(ram,primitive+20)!=0) return false;
    return static_cast<std::int32_t>(ram.u32(primitive))==int(s.layout[1])-7*16 &&
        static_cast<std::int32_t>(ram.u32(primitive+4))==int(s.layout[2])+(18+24*int(row))*16;
}
} // namespace at1::source_ui::item_list
