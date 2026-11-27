#pragma once
// Japanese retail illustrated Help, after its actual type-15 constructor.
// No guest template, translation, image, selector, or position is rewritten.
#include "at1_ui_text.hpp"
#include "ps2/memory.hpp"
#include <array>

namespace ps2::at1_help_layout {
struct Style { unsigned cell, gap, columns; };
inline constexpr std::array styles{
    Style{18,4,13}, // illustrated retail geometry
    Style{18,2,24}, Style{16,2,28}, Style{14,2,31}, Style{12,1,34}, // proportional
    Style{14,0,16}, Style{12,0,20}, Style{11,1,21}, // fixed-width controls / fonts
};

inline bool illustrated_owner(const Cpu &c, unsigned continuation=0x1171bc) {
    constexpr unsigned box=0x435990, art=0x4359c0;
    const auto sp=c.r[29].w[0];
    if (c.r[21].w[0]!=box || c.r[28].w[0]!=0xa7ea70 || c.r[31].w[0]!=continuation ||
        (sp&15) || sp<0x100000 || sp>kRamSize-2352 ||
        ld32(sp+2216)!=0x1163f4 || ld32(sp+2256)!=0x11907c || ld32(sp+2272)!=0x11e4e8 ||
        ld32(sp+2304)!=0x11e430 || ld32(sp+2336)!=0x2ccdf0) return false;
    const auto owner=ld32(sp+2320); // Help $s0 saved by 0x11e3d4
    if ((owner&3) || owner<0x100000 || owner>kRamSize-9828 || ld32(owner+7424)!=0x4357b0) return false;
    const auto table=ld32(owner+9824);
    const auto topic=ld16(owner+9816), page=ld16(owner+9818);
    const auto topics=table==0x891280 ? 16u : table==0x891780 ? 73u : 0u;
    if (topic>=topics || page>=9) return false;
    const auto row=table+80*topic+8+8*page;
    const auto image=ld16(row+4);
    const auto source=ld32(row);
    return image<105 && ld16(art+8)==image && ld32(art)==0x416908 &&
           ld16(art+4)==26 && ld16(art+6)==178 && ld16(art+12)==0 &&
           ld32(box)==0xc265b0 && ld16(box+4)==24 && ld16(box+6)==39 && ld16(box+12)==15 &&
           ld32(box+16)==0x040d && ld32(box+20)==0 &&
           source!=0 && ld32(box+24)==source && ld32(sp+464)==source;
}

// Shared producer/draw geometry: never install the derived style if the
// exact original rectangle or scale would reject that layout at draw time.
inline bool illustrated_geometry(const Cpu &c,unsigned o,unsigned cell,unsigned gap) {
    return o==c.r[29].w[0]+464 && ld32(0x56e288)==0x3f800000 && ld32(0x56e28c)==0x3f800000 &&
        ld8(o+4)==16 && !ld16(o+20) && ld16(o+22)==cell*16 && ld16(o+24)==cell*16 &&
        !ld16(o+26) && ld16(o+28)==gap*16 && ld8(o+30)==13 && ld8(o+31)==255 && !ld16(o+48) &&
        ld16(o+174)==100 && ld16(o+176)==100 &&
        ld32(o+8)==c.r[22].w[0]+24*16 && ld32(o+12)==c.r[30].w[0]+39*16;
}

// The generated caller uses the real 0x132af0 and resumes at its existing
// post-constructor label. Style fields in the *local* text object identify
// the attempt after a yielded call; there is no sidecar state to unwind.
inline bool prepare(Cpu &c) {
    if (!illustrated_owner(c)) return false;
    const auto o=c.r[29].w[0]+464;
    const auto target=at1_ui_text::direct_layout_target(ld32(o));
    if (target.empty()) return false; // JP, absent, stale or non-direct entry
    // The retail measure/parser owns CR, IM, punctuation and glyph metrics.
    // All retry widths must stay within the original 20-row array's admission.
    const auto install=[&](Style s) {
        c.r[16].d[0]=c.r[17].d[0]=c.r[18].d[0]=s.cell;
        st16(o+22,s.cell*16);st16(o+24,s.cell*16);
        st16(o+28,s.gap*16);st8(o+30,s.columns);
    };
    // The regular illustrated corpus has a cold, measured word layout.
    // Use the chosen square font and leave row breaks to that immutable
    // buffer's scoped draw. No native per-character measuring retries.
    if(const auto style=at1_ui_text::illustrated_help_style(ld32(o));style &&
       c.r[16].w[0]==18 && c.r[17].w[0]==18 && c.r[18].w[0]==18 && illustrated_geometry(c,o,18,4)) {
        install({style->cell,style->gap,13});return false;
    }
    if (ld16(o+48)==0) {
        if (c.r[16].w[0]!=18 || c.r[17].w[0]!=18 || c.r[18].w[0]!=18 ||
            ld16(o+22)!=288 || ld16(o+24)!=288 || ld16(o+28)!=64 || ld8(o+30)!=13) return false;
        return true;
    }
    unsigned attempt=0;
    while (attempt<styles.size() && (styles[attempt].cell!=c.r[18].w[0] ||
           styles[attempt].gap*16!=ld16(o+28) || styles[attempt].columns!=ld8(o+30))) ++attempt;
    if (attempt==styles.size()) return false;
    // A full trailing glyph cell bounds the ink after the last pen advance.
    // The text starts at x=24, panel ends at x=288. Reserve twelve px of frame
    // margin, and three px of vertical separation from the untouched art.
    constexpr unsigned width=252*16, height=(178-39-3)*16;
    const auto size=styles[attempt].cell*16;
    if (ld16(o+48)<=20 && ld16(o+170)+size<=width && ld16(o+172)<=height) {
        // Preserve the original unmeasured painting path for stock-fitting RU.
        if (attempt==0) st16(o+48,0);
        return false;
    }
    if (++attempt==styles.size()) {
        // Unrecognized future content keeps the original consumer, never a
        // truncated result. The authored illustrated corpus is a fit gate.
        install(styles[0]);st16(o+48,0);return false;
    }
    install(styles[attempt]);return true;
}
}
