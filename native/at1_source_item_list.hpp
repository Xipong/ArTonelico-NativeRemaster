#pragma once
#include "at1_pointer.hpp"
#include "at1_source_ram_view.hpp"
#include "at1_list_records.hpp"
#include <algorithm>
#include <cstdint>
#include <span>

// Items, Recipe and Shop share the retail 142xxx list. Decode that source
// format once; each adapter still owns its allocation, stage, presentation
// receipt and original setter/selected-ID consumer. Nothing here writes RAM
// or authorizes an action from a source address alone.
namespace at1::source_ui::item_list {
using Ram = SourceRamView;
using Rect = ps2::at1_pointer::Rect;
inline bool row_record(SourceRamView ram, unsigned table, unsigned highlight, unsigned row) {
    const auto a=table+(highlight+row)*48;
    if (!ram.range(a,48)) return false;
    const auto atlas=ram.u32(a);
    // 142338 writes -1 for a hidden highlight or 0 for the selected one.
    // 117d6c uses +8 as an atlas-record index, so other values invalidate
    // the presented geometry in BOTH consumers, including pending input.
    const int subframe=ram.s16(a+8);
    return (subframe==-1 || subframe==0) && ram.s16(a+12)==25 &&
        ram.s16(a+4)==-7 && ram.s16(a+6)==18+24*int(row) &&
        ram.u32(a+16)==273 && ram.u32(a+20)==20 &&
        (atlas==0x411480 || atlas==0x4114d0 || atlas==0x411520) && ram.range(atlas,60) &&
        ram.s16(atlas+12)==20 && ram.s16(atlas+16)==0 && ram.s16(atlas+18)==0;
}

// The caller authenticates the allocation, mode and count. The shared
// selector must have settled at the same origin as the row renderer.
template<class State>
bool read_page(Ram ram,unsigned g,State &s,int rows) {
    if (ram.u32(g+12)!=unsigned(rows) || ram.u32(g+24)!=unsigned(s.count) ||
        ram.s16(g+1082)!=s.count || ram.s16(g+1084)!=1 || ram.s16(g+1086)!=0 ||
        ram.s16(g+1090)!=std::min(s.count,rows)) return false;
    s.scroll=ram.s16(g+1092); s.selected=ram.s16(g+1088);
    if (s.scroll<0 || s.scroll>std::max(0,s.count-rows) || ram.u32(g+2144)!=unsigned(s.scroll) ||
        (s.count==0 ? (s.selected!=0 || s.scroll!=0) :
         (s.selected<s.scroll || s.selected>=std::min(s.count,s.scroll+rows)))) return false;
    s.visible=std::min(rows,s.count-s.scroll);
    s.selector_flags=ram.u16(g+1094);
    // A transient/faded list must not retain the settled list's input surface.
    if (!(s.selector_flags&0x100) || ram.s16(g+2172)!=0 || ram[g+2185]!=1 ||
        ram[g+2212]!=128 || ram[g+2214]!=0 || ram.s16(g+2252)!=0 ||
        ram.s16(g+2260)!=0 || ram.s16(g+2262)!=0) return false;
    const unsigned x=ram.u32(g+2228), y=ram.u32(g+2232);
    if ((x&15) || (y&15) || x<1728*16 || x>(1728+640)*16 ||
        y<1824*16 || y>(1824+448)*16) return false;
    s.layout[1]=x;
    s.layout[2]=y;
    return true;
}

template<class Snapshot>
bool read(Ram ram, unsigned list, Snapshot &s, bool allow_empty=false) {
    if (!ram.range(list,21552+566*2)) return false;
    const auto g=list+16;
    s.mode=ram.s16(list+4); s.count=ram.s16(list+21550);
    if ((s.mode!=3 && s.mode!=4) || s.count<0 || (!allow_empty && s.count==0) || s.count>566) return false;
    const unsigned table=s.mode==3?0x4207b0:0x41f070;
    // 142CA8 passes descriptor word +16 in a3 and word +8 on the stack.
    const unsigned stride=s.mode==3?4:5, highlight=s.mode==3?46:56;
    if (!ram.range(table,(highlight+10)*48) || ram.u32(g)!=table ||
        ram.u32(g+16)!=6 || ram.u32(g+20)!=stride ||
        ram.u32(g+28)!=unsigned(ram.s16(list+6)) || ram.u32(g+28)<1 ||
        ram.u32(g+28)>unsigned((20416-2304)/(std::max(s.count,1)*8)) || ram.u32(g+32)!=unsigned(s.mode) ||
        ram.u32(g+36)!=list+2304 || ram.u32(g+40)!=4 || ram.u32(g+44)!=highlight ||
        !read_page(ram,g,s,10)) return false;
    s.layout[0]=table;
    s.layout[3]=ram.u16(list);
    s.layout[4]=ram.u16(list+2);
    s.layout[5]=ram.u16(list+6);
    s.layout[6]=highlight;
    for (int i=0;i<s.visible;++i)
        if (!row_record(ram,table,highlight,i)) return false;
    if (s.count==0 && !std::ranges::all_of(ram.read(g+58,1024),[](auto v){return v==0;})) return false;
    const auto count = static_cast<unsigned>(s.count);
    s.records = {ram.read(list + 20416, 2 * count), ram.read(g + 58, count),
                 ram.read(list + 21552, 2 * count), ram.read(list + 2304, count * 8 * ram.u32(g + 28))};
    return true;
}

// Every visible row's template was validated by the live read above.
// No guest code runs between that read and the draw observation.
template<class Snapshot>
bool rectangle(Ram ram,const Snapshot &s,unsigned row,Rect &out) {
    if (row>=unsigned(s.visible)) return false;
    const auto a=s.layout[0]+(s.layout[6]+row)*48;
    const int x=int(s.layout[1]/16)-1728+ram.s16(a+4);
    const int y=int(s.layout[2]/16)-1824+ram.s16(a+6);
    const int width=int(ram.u32(a+16)),height=int(ram.u32(a+20));
    if (x<0 || y<0 || x+width>640 || y+height>448) return false;
    out={x,y,x+width,y+height};
    return true;
}

// Capture the actual type25 strip or type11 Shop panel after the shared list writer. The
// source list records only predict the other visible rows after this witness;
// they do not substitute for an emitted selected highlight.
template<class Snapshot>
bool rendered_row(Ram ram, const Snapshot &s, unsigned widget, unsigned pc,
                  unsigned stack, unsigned sprite, unsigned &row) {
    if (pc!=(s.mode==5?0x11715cu:0x117e68u) || !ram.range(stack,2288) ||
        ram.u32(stack+2216)!=0x1163f4 || ram.u32(stack+2232)!=widget ||
        ram.u32(stack+2256)!=0x1425fc) return false;
    const auto first=s.layout[0]+s.layout[6]*48;
    if (sprite<first || (sprite-first)%48) return false;
    row=(sprite-first)/48;
    Rect rect{};
    if (!rectangle(ram,s,row,rect) || ram.s16(sprite+8)!=0) return false;
    const auto x=unsigned(rect.left+1728)*16,y=unsigned(rect.top+1824)*16;
    if (s.mode==5) {
        const auto p=stack+272;
        return ram.u32(p)==0x411570 && ram.u32(p+4)==x && ram.u32(p+8)==y &&
            ram.u32(p+12)==271*16 && ram.u32(p+16)==44*16;
    }
    const auto p=stack+1696;
    return ram.u32(p)==x && ram.u32(p+4)==y && ram.u32(p+8)==273*16 &&
        ram.u32(p+24)==ram.u32(sprite) && (ram.u32(p+28)&7)==5 && !ram.s16(p+20);
}
} // namespace at1::source_ui::item_list
