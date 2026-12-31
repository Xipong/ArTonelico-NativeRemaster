#pragma once
// Retail Help: catalogue and panel geometry shared by cold planning, the
// illustrated type-15 constructor retry and the final text draw.
// No guest template, translation, image, selector, or position is rewritten.
#include "at1_ui_text.hpp"
#include "ps2/memory.hpp"
#include <array>

namespace ps2::at1_help_layout {
struct Section {
    unsigned table, topics;
    constexpr unsigned row(unsigned topic,unsigned page) const {
        return table+80*topic+8+8*page;
    }
};
inline constexpr std::array sections{Section{0x891280,16},Section{0x891780,73}};
inline constexpr unsigned pages_per_topic=9;

// Twelve pixels inside the plain paper; illustrated text stops three pixels
// before the artwork. The renderer measures in sixteenths of a pixel.
inline constexpr unsigned paper_width=288, paper_height=365, x=24, y=39, art_y=178;
inline constexpr unsigned width=(paper_width-x-12)*16, plain_height=(paper_height-y-12)*16;
inline constexpr unsigned illustrated_height=(art_y-y-3)*16;

struct Style { unsigned cell, gap, columns; };
inline constexpr std::array styles{
    Style{18,4,13}, // stock geometry on both papers
    Style{18,2,24}, Style{16,2,28}, Style{14,2,31}, Style{12,1,34}, // proportional
    Style{14,0,16}, Style{12,0,20}, Style{11,0,21}, // fixed-width controls / fonts
};

inline constexpr auto stock=styles.front();

// Both papers are selected by the same Help frame. Authenticate its ancestry
// and table before reading the active page, not just the visible text pointer.
inline unsigned selected_row(const Cpu &c,unsigned widgets,unsigned continuation) {
    const auto sp=c.r[29].w[0];
    if (c.r[31].w[0]!=continuation || (sp&15) || sp<0x100000 || sp>kRamSize-2352 ||
        ld32(sp+2216)!=0x1163f4 || ld32(sp+2256)!=0x11907c || ld32(sp+2272)!=0x11e4e8 ||
        ld32(sp+2304)!=0x11e430 || ld32(sp+2336)!=0x2ccdf0) return 0;
    const auto owner=ld32(sp+2320); // Help $s0 saved by 0x11e3d4
    if ((owner&3) || owner<0x100000 || owner>kRamSize-9828 || ld32(owner+7424)!=widgets) return 0;
    const auto table=ld32(owner+9824);
    const auto topic=ld16(owner+9816), page=ld16(owner+9818);
    for (const auto section:sections)
        if (table==section.table && topic<section.topics && page<pages_per_topic)
            return section.row(topic,page);
    return 0;
}

inline unsigned text_object(const Cpu &c) { return c.r[29].w[0]+464; }

inline bool text_box(unsigned box,unsigned source) {
    return ld32(box)==0xc265b0 && ld16(box+4)==x && ld16(box+6)==y &&
           ld32(box+16)==0x040d && !ld32(box+20) && ld32(box+24)==source;
}

inline bool illustrated_owner(const Cpu &c,unsigned continuation) {
    constexpr unsigned widgets=0x4357b0, box=widgets+480, art=box+48;
    if (c.r[21].w[0]!=box || c.r[28].w[0]!=0xa7ea70) return false;
    const auto row=selected_row(c,widgets,continuation);
    if (!row) return false;
    const auto image=ld16(row+4);
    const auto source=ld32(row);
    return image<105 && ld16(art+8)==image && ld32(art)==0x416908 &&
           ld16(art+4)==26 && ld16(art+6)==art_y && ld16(art+12)==0 &&
           ld16(box+12)==15 && text_box(box,source) && source && ld32(text_object(c))==source;
}

inline bool plain_owner(const Cpu &c,unsigned continuation) {
    constexpr unsigned widgets=0x435390, box=widgets+864;
    if (c.r[21].w[0]!=box) return false;
    const auto row=selected_row(c,widgets,continuation);
    if (!row) return false;
    const auto source=ld32(row);
    return ld16(row+4)==65535 && ld32(text_object(c))==source &&
           ld32(widgets)==0x4111e0 && !ld32(widgets+4) && ld32(widgets+12)==13 &&
           ld32(widgets+16)==paper_width && ld32(widgets+20)==paper_height &&
           ld32(box+12)==15 && text_box(box,source);
}

inline bool stock_cells(unsigned o) {
    return ld16(o+22)==stock.cell*16 && ld16(o+24)==stock.cell*16 &&
           ld16(o+28)==stock.gap*16 && ld8(o+30)==stock.columns;
}

// At the post-constructor seam 1171bc the origin has not been set yet.
// Check the constructed style here and the final origin at 13233c.
inline bool stock_style(unsigned o) {
    return ld32(0x56e288)==0x3f800000 && ld32(0x56e28c)==0x3f800000 &&
           ld8(o+4)==16 && !ld16(o+20) && stock_cells(o) && !ld16(o+26) &&
           ld8(o+31)==255 && !ld16(o+48) && ld16(o+174)==100 && ld16(o+176)==100;
}

inline bool draw_owner(const Cpu &c,unsigned object,bool illustrated) {
    constexpr unsigned continuation=0x117640;
    if (object!=text_object(c)) return false;
    if (!(illustrated ? illustrated_owner(c,continuation) : plain_owner(c,continuation))) return false;
    return stock_style(object) && ld32(object+8)==c.r[22].w[0]+x*16 && ld32(object+12)==c.r[30].w[0]+y*16;
}

// The generated caller uses the real 0x132af0 and resumes at its existing
// post-constructor label. Style fields in the *local* text object identify
// the attempt after a yielded call; there is no sidecar state to unwind.
inline bool prepare(Cpu &c) {
    if (!illustrated_owner(c,0x1171bc)) return false;
    const auto o=text_object(c);
    const auto target=at1_ui_text::direct_layout_target(ld32(o));
    if (target.empty()) return false; // JP, absent, stale or non-direct entry
    // The retail measure/parser owns CR, IM, punctuation and glyph metrics.
    // All retry widths must stay within the original 20-row array's admission.
    const auto install=[&](Style s) {
        c.r[16].d[0]=c.r[17].d[0]=c.r[18].d[0]=s.cell;
        st16(o+22,s.cell*16);st16(o+24,s.cell*16);
        st16(o+28,s.gap*16);st8(o+30,s.columns);
    };
    // The draw scope installs the cold plan and square cell atomically.
    // Leave this object stock so even a later refusal draws stock geometry.
    const bool stock_size=c.r[16].w[0]==stock.cell && c.r[17].w[0]==stock.cell && c.r[18].w[0]==stock.cell;
    if (stock_size && stock_style(o) && at1_ui_text::has_illustrated_help_plan(ld32(o))) return false;
    // A refused measure would measure Japanese, then incorrectly accept
    // that small result for a much longer localized page. Check each style
    // before entering the retail parser, including the first stock attempt.
    const auto retry=[&](unsigned first) {
        for (unsigned i=first;i<styles.size();++i) {
            install(styles[i]);
            if (at1_ui_text::help_measure_admitted(o)) return true;
        }
        install(stock);st16(o+48,0);
        return false;
    };
    if (!ld16(o+48)) {
        if (!stock_size || !stock_cells(o)) return false;
        return at1_ui_text::help_measure_admitted(o) || retry(1);
    }
    unsigned attempt=0;
    while (attempt<styles.size() && (styles[attempt].cell!=c.r[18].w[0] ||
           styles[attempt].gap*16!=ld16(o+28) || styles[attempt].columns!=ld8(o+30))) ++attempt;
    if (attempt==styles.size()) return false;
    // A full trailing glyph cell bounds the ink after the last pen advance.
    const auto size=styles[attempt].cell*16;
    if (ld16(o+48)<=20 && ld16(o+170)+size<=width && ld16(o+172)<=illustrated_height) {
        // Preserve the original unmeasured painting path for stock-fitting RU.
        if (attempt==0) st16(o+48,0);
        return false;
    }
    return retry(attempt+1);
}
}
