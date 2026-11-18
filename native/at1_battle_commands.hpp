#pragma once
#include "at1_native_ui.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>

namespace at1::battle_commands {
// Match the text actually present in the shipped localized AT_RING_MOJI atlas.
// The recipe's longer descriptions are not the atlas's visible captions.
inline constexpr std::u32string_view captions[]{U"Атака",U"Навык",U"Защита",U"Предмет",U"Петь",U"Сменить",U"Исполнить",U"Отход",U"Отмена",U"Ждать"};
// Render supplies verified Rodin em24/4x glyphs with the command profile. Reduce
// the complete styled image uniformly to em16, never squeeze the horizontal.
// No mutable guest widget, panel size, anchor, texture UV or battle state edit.
template<class Render>
bool prepare(std::u32string_view caption, Render render, native_ui::Canvas &out, int source_baseline=-1) {
    if(caption.empty() || source_baseline < -1) return false;
    native_ui::Canvas source;
    if(!render(caption,source) || source.raster_scale!=4 || source.glyph_mode ||
       source.width>512 || source.height>128 || !source.width || !source.height ||
       source.rgba.size()!=std::size_t(source.width)*source.height*16) return false;
    const int stride=int(source.width)*4,rows=int(source.height)*4;
    int left=stride,right=-1,top=rows,bottom=-1;
    for(int y=0;y<rows;++y) for(int x=0;x<stride;++x) {
        const auto a=source.rgba[std::size_t(y)*stride+x]>>24;
        if(a>128) return false;
        if(a){left=std::min(left,x);right=std::max(right,x);top=std::min(top,y);bottom=std::max(bottom,y);}
    }
    if(right<left || bottom<top) return false;
    const int sw=right-left+1,sh=bottom-top+1;
    // Exactly 2/3 on BOTH axes. ceil only adds transparent edge coverage.
    const int w=(sw*2+2)/3,h=(sh*2+2)/3,cw=364,ch=92;
    if(w>cw-8 || h>ch-8) return false; // one logical pixel clear on every edge
    native_ui::Canvas canvas;canvas.width=91;canvas.height=23;canvas.raster_scale=4;
    // All ten original AT_RING_MOJI rows start at source U=0 in the same
    // 91x23 sprite, drawn at the panel's fixed +24,+1 label origin. Re-centering
    // each translated word introduced a different horizontal displacement.
    // Retain one logical pixel of AA safety; no glyph scaling or guest-anchor edit.
    const int ox=4;
    int oy=(ch-h)/2; // compatibility for producers without font-bearing metadata
    if(source_baseline>=0) {
        if(source_baseline<top || source_baseline>rows) return false;
        // The real em24 bearing, not a guess from the word's flattened ink.
        // A common 17.25px baseline preserves the dominant existing placement.
        // Round only the final placement: keep every 2/3 contour sample intact.
        oy=69-(2*(source_baseline-top)+1)/3;
        if(oy<4 || oy+h>ch-4) return false;
    }
    canvas.rgba.assign(cw*ch,0);
    for(int y=0;y<h;++y) for(int x=0;x<w;++x) {
        const double x0=x*1.5,x1=(x+1)*1.5,y0=y*1.5,y1=(y+1)*1.5;
        double alpha=0;std::array<double,3> rgb{};
        for(int sy=int(y0);sy<int(std::ceil(y1));++sy) for(int sx=int(x0);sx<int(std::ceil(x1));++sx) {
            if(sx>=sw || sy>=sh) continue;
            const double weight=(std::min(x1,double(sx+1))-std::max(x0,double(sx)))*(std::min(y1,double(sy+1))-std::max(y0,double(sy)));
            const auto p=source.rgba[std::size_t(top+sy)*stride+left+sx];const double a=(p>>24)*weight;
            alpha+=a;for(unsigned c=0;c<3;++c)rgb[c]+=(p>>(8*c)&255)*a;
        }
        if(!alpha) continue;
        const auto a=std::uint32_t(std::clamp(std::lround(alpha/2.25),0l,128l));
        if(!a)continue;
        std::uint32_t p=a<<24;
        for(unsigned c=0;c<3;++c)p|=std::uint32_t(std::clamp(std::lround(rgb[c]/alpha),0l,255l))<<(8*c);
        canvas.rgba[std::size_t(y+oy)*cw+x+ox]=p;
    }
    out=std::move(canvas);return true;
}
template<class Render>
bool prepare(unsigned index, Render render, native_ui::Canvas &out, int source_baseline=-1) {
    return index<std::size(captions) && prepare(captions[index],std::move(render),out,source_baseline);
}
}


