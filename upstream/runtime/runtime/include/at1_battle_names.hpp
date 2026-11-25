#pragma once
#include "at1_native_ui.hpp"
#include "at1_battle_materials.hpp"
#include "at1_ui_layout_data.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace at1::battle_names {
// These are fixed texture captions, not arbitrary dialogue or user names.
inline constexpr std::u32string_view names[]{U"Лайнер",U"Орика",U"Миша",U"Джек",U"Круше",U"Радольф",U"Аятанэ",U"Шурелия"};
namespace detail {
inline constexpr int scale_num=ui_layout::battle_names.font_px, scale_den=ui_layout::battle_source_em;
inline std::uint8_t sample(const std::vector<std::uint8_t> &body,int bw,int bh,int x,int y,
                           int numerator=scale_num) {
    // Integrate the exact outline at half-logical-pixel resolution. This is
    // source coverage, not a threshold/quantization of already rendered RGB.
    // Dense destination pairs share one footprint (24/7 source samples at
    // the default em14); authored sizes retain the same isotropic coverage.
    constexpr int footprint=2*scale_den;
    const int x0=(x/2)*footprint,x1=x0+footprint,y0=(y/2)*footprint,y1=y0+footprint;
    unsigned sum=0;
    for(int sy=y0/numerator;sy<(y1+numerator-1)/numerator && sy<bh;++sy)
        for(int sx=x0/numerator;sx<(x1+numerator-1)/numerator && sx<bw;++sx) {
            const int wx=std::min(x1,(sx+1)*numerator)-std::max(x0,sx*numerator);
            const int wy=std::min(y1,(sy+1)*numerator)-std::max(y0,sy*numerator);
            sum+=unsigned(wx*wy)*body[std::size_t(sy)*bw+sx];
        }
    return std::uint8_t((sum+footprint*footprint/2)/(footprint*footprint));
}
}
// lookup must return an exact Rodin em24/4x glyph with y,width,height,alpha.
// Caller owns font provenance and ELF/source guards. False means ORIGINAL draw.
template<class Lookup>
bool render(unsigned index, std::span<const std::u32string_view, std::size(names)> captions,
            Lookup lookup, native_ui::Canvas &out, const ui_layout::Names &profile=ui_layout::battle_names) {
    const auto quarter=[](double value,double low,double high) {
        return std::isfinite(value) && value>=low && value<=high && value*4==std::floor(value*4);
    };
    if(index>=captions.size() || profile.font_px<8 || profile.font_px>ui_layout::battle_source_em ||
       !quarter(profile.tracking_px,0,4) || !quarter(profile.space_px,0.25,24) ||
       !quarter(profile.rim_px,0,4) || profile.outline_gray<0 || profile.outline_gray>255) return false;
    int bw=0,top=4096,bottom=-4096;
    // One vertical font envelope for the complete battle-name family.
    // Per-word ink centering moves the same baseline when a name contains
    // descenders/accents. Retain original glyph bearings and a shared baseline.
    for(auto text:captions) for(auto c:text) {
        if(c==U' ') continue;
        const auto *g=lookup(c);
        if(!g || !g->width || !g->height || g->width>384 || g->height>384 ||
           g->alpha.size()!=std::size_t(g->width)*g->height || g->y < -384 || g->y>384) return false;
        top=std::min(top,g->y);bottom=std::max(bottom,g->y+int(g->height));
    }
    const int space_width=int(profile.space_px*4); // dense source pixels, before uniform reduction
    const int tracking=int(profile.tracking_px*4);
    for(auto c:captions[index]) bw+=(c==U' '?space_width:int(lookup(c)->width))+tracking;
    bw-=tracking;const int bh=bottom-top;
    if(bw<=0 || bw>2048 || bh<=0 || bh>768) return false;
    std::vector<std::uint8_t> body(std::size_t(bw)*bh);int pen=0;
    for(auto c:captions[index]) {
        if(c==U' ') { pen+=space_width+tracking;continue; }
        const auto *g=lookup(c);
        for(unsigned y=0;y<g->height;++y) for(unsigned x=0;x<g->width;++x)
            body[std::size_t(int(y)+g->y-top)*bw+pen+x]=g->alpha[std::size_t(y)*g->width+x];
        pen+=int(g->width)+tracking;
    }
    // The default em14 profile is retained; coverage is authored on a
    // half-logical-pixel lattice. Each pair of dense destination samples
    // covers exactly 24/7 source samples on both axes, with no thresholding.
    // Original AT_BATTLE uses white ink and neutral RGB50 outlines. A 7/4
    // logical-pixel default rim approximates its weight without resizing glyphs.
    // Symmetric padding cancels against centering: body pixels/baseline stay put.
    constexpr auto slot=battle_materials::slots[battle_materials::names];
    constexpr int cw=slot.width*4,ch=slot.height*4;
    const int rim_radius=int(profile.rim_px*4);
    const int sw=2*((bw*profile.font_px+2*detail::scale_den-1)/(2*detail::scale_den));
    const int sh=2*((bh*profile.font_px+2*detail::scale_den-1)/(2*detail::scale_den));
    const int w=sw+2*rim_radius,h=sh+2*rim_radius;
    if(w>cw-2 || h>ch-2) return false;
    std::vector<std::uint8_t> ink(std::size_t(w)*h);
    // Ceil adds only transparent edge coverage, not a stretched final sample.
    for(int y=0;y<sh;++y) for(int x=0;x<sw;++x)
        ink[std::size_t(y+rim_radius)*w+x+rim_radius]=detail::sample(body,bw,bh,x,y,profile.font_px);
    native_ui::Canvas canvas;canvas.width=slot.width;canvas.height=slot.height;canvas.raster_scale=4;
    canvas.rgba.assign(cw*ch,0);const int ox=(cw-w)/2,oy=(ch-h)/2;
    for(int y=0;y<h;++y) for(int x=0;x<w;++x) {
        unsigned rim=0;
        if(rim_radius)for(int dy=-rim_radius;dy<=rim_radius;++dy) for(int dx=-rim_radius;dx<=rim_radius;++dx)
            if(x+dx>=0 && x+dx<w && y+dy>=0 && y+dy<h)
                rim=std::max(rim,unsigned(ink[std::size_t(y+dy)*w+x+dx]));
        const unsigned a=ink[std::size_t(y)*w+x],remain=(rim*(255-a)+127)/255,alpha=a+remain;
        if(!alpha) continue;
        const unsigned shade=(255*a+unsigned(profile.outline_gray)*remain+alpha/2)/alpha;
        canvas.rgba[std::size_t(y+oy)*cw+x+ox]=shade*0x010101u|(((alpha*128+127)/255)<<24);
    }
    out=std::move(canvas);return true;
}
template<class Lookup>
bool render(unsigned index, Lookup lookup, native_ui::Canvas &out,
            const ui_layout::Names &profile=ui_layout::battle_names) {
    return render(index,std::span{names},std::move(lookup),out,profile);
}
}


