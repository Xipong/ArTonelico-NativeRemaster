#pragma once
#include "at1_native_ui.hpp"
#include "at1_battle_materials.hpp"
#include "at1_ui_layout_data.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>

namespace at1::battle_commands {
// Match the text actually present in the shipped localized AT_RING_MOJI atlas.
// The recipe's longer descriptions are not the atlas's visible captions.
// Match the earlier narrow localized lettering more closely, using one
// contour ratio and rim for all commands, before the fixed vertical size
// and baseline are applied. This is not an exact reconstruction of its font.
inline constexpr unsigned ink_width_percent=82;
inline constexpr int outline_dense=7;
inline constexpr std::u32string_view captions[]{U"Атака",U"Навык",U"Защита",U"Предмет",U"Петь",U"Сменить",U"Исполнить",U"Отход",U"Отмена",U"Ждать"};
// Render supplies verified Days One em24/4x glyphs with the command profile. Reduce
// the complete upright styled image uniformly using the authored command size.
// No mutable guest widget, panel size, anchor, texture UV or battle state edit.
template<class Render>
bool prepare(std::u32string_view caption, Render render, native_ui::Canvas &out, int source_baseline=-1,
             const ui_layout::Commands &profile=ui_layout::battle_commands) {
    constexpr auto slot=battle_materials::slots[battle_materials::commands];
    constexpr int cw=slot.width*4, ch=slot.height*4, scale_den=ui_layout::battle_source_em;
    const auto quarter=[](double value,double low,double high) {
        return std::isfinite(value) && value>=low && value<=high && value*4==std::floor(value*4);
    };
    if(caption.empty() || source_baseline < -1 || profile.font_px<8 || profile.font_px>scale_den ||
       !quarter(profile.margin_px,0,11.25) || !quarter(profile.baseline_px,0,slot.height)) return false;
    const int scale_num=profile.font_px, margin=int(profile.margin_px*4);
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
    // The measured 91x23 source bounds leave space for the heavier rim
    // while keeping the same scale for all words. Ceil adds transparent edge coverage.
    const int w=(sw*scale_num+scale_den-1)/scale_den,h=(sh*scale_num+scale_den-1)/scale_den;
    if(w>cw-2*margin || h>ch-2*margin) return false;
    native_ui::Canvas canvas;canvas.width=slot.width;canvas.height=slot.height;canvas.raster_scale=4;
    // All ten original AT_RING_MOJI rows start at source U=0 in the same
    // 91x23 sprite, drawn at the panel's fixed +24,+1 label origin. Re-centering
    // each translated word introduced a different horizontal displacement.
    // The default rim starts half a logical pixel in; the profile can adjust
    // that inset while keeping the unchanged source slot and left alignment.
    const int ox=margin;
    int oy=(ch-h)/2; // compatibility for producers without font-bearing metadata
    if(source_baseline>=0) {
        if(source_baseline<top || source_baseline>rows) return false;
        // The real em24 bearing, not a guess from the word's flattened ink.
        // The default common 16.5px baseline leaves the contour's tall body,
        // thick rim and Cyrillic descenders inside the 23px source crop.
        oy=int(profile.baseline_px*4)-((source_baseline-top)*scale_num+scale_den/2)/scale_den;
        if(oy<margin || oy+h>ch-margin) return false;
    }
    canvas.rgba.assign(cw*ch,0);
    const double step=double(scale_den)/scale_num;
    for(int y=0;y<h;++y) for(int x=0;x<w;++x) {
        const double x0=x*step,x1=(x+1)*step,y0=y*step,y1=(y+1)*step;
        double alpha=0;std::array<double,3> rgb{};
        for(int sy=int(y0);sy<int(std::ceil(y1));++sy) for(int sx=int(x0);sx<int(std::ceil(x1));++sx) {
            if(sx>=sw || sy>=sh) continue;
            const double weight=(std::min(x1,double(sx+1))-std::max(x0,double(sx)))*(std::min(y1,double(sy+1))-std::max(y0,double(sy)));
            const auto p=source.rgba[std::size_t(top+sy)*stride+left+sx];const double a=(p>>24)*weight;
            alpha+=a;for(unsigned c=0;c<3;++c)rgb[c]+=(p>>(8*c)&255)*a;
        }
        if(!alpha) continue;
        const auto a=std::uint32_t(std::clamp(std::lround(alpha/(step*step)),0l,128l));
        if(!a)continue;
        std::uint32_t p=a<<24;
        for(unsigned c=0;c<3;++c)p|=std::uint32_t(std::clamp(std::lround(rgb[c]/alpha),0l,255l))<<(8*c);
        canvas.rgba[std::size_t(y+oy)*cw+x+ox]=p;
    }
    out=std::move(canvas);return true;
}
template<class Render>
bool prepare(unsigned index, Render render, native_ui::Canvas &out, int source_baseline=-1,
             const ui_layout::Commands &profile=ui_layout::battle_commands) {
    return index<std::size(captions) && prepare(captions[index],std::move(render),out,source_baseline,profile);
}
}


