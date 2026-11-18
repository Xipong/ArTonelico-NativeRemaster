#pragma once
#include "at1_native_ui.hpp"
#include <algorithm>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace at1::battle_names {
// These are fixed texture captions, not arbitrary dialogue or user names.
inline constexpr std::u32string_view names[]{U"Лайнер",U"Орика",U"Миша",U"Джек",U"Круше",U"Радольф",U"Аятанэ",U"Шурелия"};
namespace detail {
inline std::uint8_t sample(const std::vector<std::uint8_t> &body,int bw,int bh,int x,int y) {
    const int x0=x*24,x1=x0+24,y0=y*24,y1=y0+24;
    unsigned sum=0;
    for(int sy=y0/13;sy<(y1+12)/13 && sy<bh;++sy)
        for(int sx=x0/13;sx<(x1+12)/13 && sx<bw;++sx) {
            const int wx=std::min(x1,(sx+1)*13)-std::max(x0,sx*13);
            const int wy=std::min(y1,(sy+1)*13)-std::max(y0,sy*13);
            sum+=unsigned(wx*wy)*body[std::size_t(sy)*bw+sx];
        }
    return std::uint8_t((sum+288)/576);
}
}
// lookup must return an exact Rodin em24/4x glyph with y,width,height,alpha.
// Caller owns font provenance and ELF/source guards. False means ORIGINAL draw.
template<class Lookup>
bool render(unsigned index, std::span<const std::u32string_view, std::size(names)> captions,
            Lookup lookup, native_ui::Canvas &out) {
    if(index>=captions.size()) return false;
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
    constexpr int space_width=20; // dense source pixels, before uniform reduction
    for(auto c:captions[index]) bw+=(c==U' '?space_width:int(lookup(c)->width))+4;
    bw-=4;const int bh=bottom-top;
    if(bw<=0 || bw>2048 || bh<=0 || bh>768) return false;
    std::vector<std::uint8_t> body(std::size_t(bw)*bh);int pen=0;
    for(auto c:captions[index]) {
        if(c==U' ') { pen+=space_width+4;continue; }
        const auto *g=lookup(c);
        for(unsigned y=0;y<g->height;++y) for(unsigned x=0;x<g->width;++x)
            body[std::size_t(int(y)+g->y-top)*bw+pen+x]=g->alpha[std::size_t(y)*g->width+x];
        pen+=int(g->width)+4;
    }
    // Uniform 13/24 resampling, never horizontal squeezing. Keep a dedicated
    // source-colour outline after reduction so small battle captions remain legible.
    // Integer footprint coordinates use 1/13 source-pixel units: every output
    // sample covers exactly 24/13 pixels on both axes. Rounding canvas extents
    // must not change the transform (bw/sw and bh/sh distort it independently).
    // Original AT_BATTLE uses white ink and neutral RGB50 outlines. A 7/4
    // logical-pixel rim approximates its weight without resizing the glyphs.
    // Symmetric padding cancels against centering: body pixels/baseline stay put.
    constexpr int rim_radius=7;
    const int sw=(bw*13+23)/24,sh=(bh*13+23)/24;
    const int w=sw+2*rim_radius,h=sh+2*rim_radius,cw=256,ch=72;
    if(w>cw-8 || h>ch-4) return false;
    std::vector<std::uint8_t> ink(std::size_t(w)*h);
    // Ceil adds only transparent edge coverage, not a stretched final sample.
    for(int y=0;y<sh;++y) for(int x=0;x<sw;++x)
        ink[std::size_t(y+rim_radius)*w+x+rim_radius]=detail::sample(body,bw,bh,x,y);
    native_ui::Canvas canvas;canvas.width=64;canvas.height=18;canvas.raster_scale=4;
    canvas.rgba.assign(cw*ch,0);const int ox=(cw-w)/2,oy=(ch-h)/2;
    for(int y=0;y<h;++y) for(int x=0;x<w;++x) {
        unsigned rim=0;
        for(int dy=-rim_radius;dy<=rim_radius;++dy) for(int dx=-rim_radius;dx<=rim_radius;++dx)
            if(x+dx>=0 && x+dx<w && y+dy>=0 && y+dy<h)
                rim=std::max(rim,unsigned(ink[std::size_t(y+dy)*w+x+dx]));
        const unsigned a=ink[std::size_t(y)*w+x],remain=(rim*(255-a)+127)/255,alpha=a+remain;
        if(!alpha) continue;
        const unsigned shade=(255*a+50*remain+alpha/2)/alpha;
        canvas.rgba[std::size_t(y+oy)*cw+x+ox]=shade*0x010101u|(((alpha*128+127)/255)<<24);
    }
    out=std::move(canvas);return true;
}
template<class Lookup>
bool render(unsigned index, Lookup lookup, native_ui::Canvas &out) {
    return render(index,std::span{names},std::move(lookup),out);
}
}

