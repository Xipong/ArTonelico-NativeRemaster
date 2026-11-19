#pragma once
// Native PC-page layout in the full-window 1080-high logical domain. Source
// widget/GS coordinates are deliberately absent from this producer.
#include "at1_window_ui.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace at1::pc_layout {
using ui_coordinates::CanvasSpace;
using ui_coordinates::RectD;
inline constexpr unsigned row_count=7;
struct Layout {
    CanvasSpace space{};
    RectD panel{}, title{}, note{};
    std::array<RectD,row_count> rows{};
    std::array<RectD,2> arrows{};
    unsigned arrow_row=row_count;
};
struct Text {
    std::u32string title, note;
    // Authenticated page strings retain their original two-character selector
    // prefix. The native selection plate supplies the visible highlight.
    std::array<std::u32string,row_count> rows;
};

inline bool same_space(const CanvasSpace &a,const CanvasSpace &b) {
    const auto &x=a.display,&y=b.display;
    return a.width==b.width && a.height==b.height && x.revision==y.revision &&
        x.client_width==y.client_width && x.client_height==y.client_height &&
        x.drawable_width==y.drawable_width && x.drawable_height==y.drawable_height;
}
inline bool same_rect(RectD a,RectD b) {
    return a.left==b.left && a.top==b.top && a.right==b.right && a.bottom==b.bottom;
}
template<std::size_t N> inline bool same_rects(const std::array<RectD,N> &a,const std::array<RectD,N> &b) {
    for(std::size_t i=0;i<N;++i)if(!same_rect(a[i],b[i]))return false;
    return true;
}
inline bool hit(const CanvasSpace &space,RectD bounds,int x,int y) {
    return ui_coordinates::normalized_hit(space,x,y,bounds);
}
inline bool make_layout(const CanvasSpace &space,unsigned selected,bool adjustable,Layout &out) {
    if(!ui_coordinates::valid(space) || selected>=row_count)return false;
    // Width follows the live display aspect. The common height, row pitch,
    // text sizes and insets remain authored logical units across DPI changes.
    const double margin=std::clamp(space.width*.05,24.0,96.0);
    const double width=std::min(1440.0,space.width-2*margin);
    if(width<320)return false;
    const double left=(space.width-width)/2;
    Layout next;next.space=space;
    next.panel={left,72,left+width,1008};
    next.title={left+48,112,left+width-48,184};
    next.note={left+48,872,left+width-48,960};
    for(unsigned i=0;i<row_count;++i)
        next.rows[i]={left+32,224+88.0*i,left+width-32,296+88.0*i};
    if(adjustable) {
        const auto r=next.rows[selected];next.arrow_row=selected;
        next.arrows={RectD{r.left+12,r.top+14,r.left+56,r.bottom-14},
                     RectD{r.right-56,r.top+14,r.right-12,r.bottom-14}};
    }
    out=next;return true;
}

namespace detail {
constexpr std::uint32_t rgba(unsigned r,unsigned g,unsigned b,unsigned a=255) {
    return r|(g<<8)|(b<<16)|(a<<24);
}
// Existing PC-menu palette. Geometry is native; no texture/name guesses or new
// asset dependency is needed for the settings panel and its selection.
inline constexpr auto panel=rgba(12,14,20),frame=rgba(96,104,124),title=rgba(240,200,110),
    text=rgba(226,229,236),selection=rgba(236,190,88),selected_text=rgba(16,16,20),dim=rgba(140,146,162);
inline std::uint32_t fade(std::uint32_t color,unsigned opacity) {
    return (color&0xffffffu)|(((color>>24)*opacity/128)<<24);
}
struct Line {std::vector<native_ui::Glyph> glyphs;double width{};};
inline bool measure(std::u32string_view text,window_ui::Raster raster,Line &out) {
    if(!raster || text.size()>60)return false;
    Line next;double pen=0;
    for(const auto scalar:text) {
        native_ui::Glyph glyph;
        if(!raster(scalar,glyph) || glyph.advance<1 || glyph.advance>24)return false;
        next.width=pen+1; // final tile, including its actual ink margin
        pen+=double(glyph.advance)/24;
        next.glyphs.push_back(std::move(glyph));
    }
    out=std::move(next);return true;
}
inline void append(const Line &line,double x,double y,double size,std::uint32_t color,
                   std::vector<window_ui::GlyphQuad> &out) {
    double pen=0;
    for(const auto &glyph:line.glyphs) {
        out.push_back({x+pen,y,size,glyph,color});
        pen+=double(glyph.advance)*size/24;
    }
}
inline RectD inset(RectD r,double value) {return {r.left+value,r.top+value,r.right-value,r.bottom-value};}
}

inline bool compose(const CanvasSpace &space,std::uint64_t frame,std::uint64_t epoch,
                    const Text &text,unsigned selected,bool adjustable,unsigned opacity,
                    window_ui::Raster raster,window_ui::Canvas &out,Layout &geometry) {
    Layout layout;
    if(!frame || !epoch || opacity>128 || !make_layout(space,selected,adjustable,layout))return false;
    detail::Line heading,note;
    if(!detail::measure(text.title,raster,heading) || heading.glyphs.empty() ||
       !detail::measure(text.note,raster,note))return false;
    std::array<detail::Line,row_count> names,values;
    double body=40;
    for(unsigned i=0;i<row_count;++i) {
        std::u32string_view label=text.rows[i];
        if(label.size()<3 || (label[0]!=U' '&&label[0]!=U'>') || label[1]!=U' ')return false;
        label.remove_prefix(2);
        const auto split=label.find(U": ");
        if(!detail::measure(label.substr(0,split),raster,names[i]) || names[i].glyphs.empty())return false;
        if(split!=label.npos && !detail::measure(label.substr(split+2),raster,values[i]))return false;
        const auto row=layout.rows[i];
        const double available=row.right-row.left-144-(values[i].glyphs.empty()?0:28);
        const double width=names[i].width+values[i].width;
        if(available<=0)return false;
        body=std::min(body,available/width);
    }
    const double title_size=std::min(48.0,(layout.title.right-layout.title.left)/heading.width);
    const double note_size=note.width?std::min(32.0,(layout.note.right-layout.note.left)/note.width):32;
    if(body<20 || title_size<24 || note_size<20)return false;
    window_ui::Canvas next;next.space=space;next.frame=frame;next.owner_epoch=epoch;
    const auto fill=[&](RectD bounds,std::uint32_t color){next.fills.push_back({bounds,detail::fade(color,opacity)});};
    // The original child chrome was emitted before its source text hook. Cover
    // that whole picture with one complete native panel, never relocated text
    // floating over a stale source-coordinate selection or arrow.
    fill({0,0,space.width,space.height},detail::panel);
    fill(layout.panel,detail::frame);fill(detail::inset(layout.panel,2),detail::panel);
    fill({layout.title.left,200,layout.title.right,202},detail::frame);
    detail::append(heading,layout.title.left,layout.title.top,title_size,detail::fade(detail::title,opacity),next.glyphs);
    for(unsigned i=0;i<row_count;++i) {
        const auto row=layout.rows[i];const bool active=i==selected;
        fill(row,active?detail::selection:detail::frame);
        if(!active)fill(detail::inset(row,1),detail::panel);
        const double left=row.left+72,right=row.right-72,y=(row.top+row.bottom-body)/2;
        const auto color=detail::fade(active?detail::selected_text:detail::text,opacity);
        const double name_x=values[i].glyphs.empty()?(left+right-names[i].width*body)/2:left;
        detail::append(names[i],name_x,y,body,color,next.glyphs);
        detail::append(values[i],right-values[i].width*body,y,body,color,next.glyphs);
    }
    fill({layout.note.left,850,layout.note.right,852},detail::frame);
    detail::append(note,layout.note.left,layout.note.top,note_size,detail::fade(detail::dim,opacity),next.glyphs);
    if(adjustable)for(unsigned i=0;i<2;++i) {
        detail::Line arrow;
        if(!detail::measure(i?U">":U"<",raster,arrow))return false;
        const auto box=layout.arrows[i];const double size=32;
        detail::append(arrow,(box.left+box.right-arrow.width*size)/2,(box.top+box.bottom-size)/2,
                       size,detail::fade(detail::selected_text,opacity),next.glyphs);
    }
    if(!window_ui::valid(next))return false;
    out=std::move(next);geometry=layout;return true;
}
} // namespace at1::pc_layout
