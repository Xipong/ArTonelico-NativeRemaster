#pragma once
#include "at1_native_ui.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string_view>
#include <vector>

namespace at1::battle_names {
// These are fixed texture captions, not arbitrary dialogue or user names.
inline constexpr std::u32string_view names[]{U"Лайнер",U"Орика",U"Миша",U"Джек",U"Круше",U"Радольф",U"Аятанэ",U"Шурелия"};
// lookup must return an exact Rodin em24/4x glyph with y,width,height,alpha.
// Caller owns font provenance and ELF/source guards. False means ORIGINAL draw.
template<class Lookup>
bool render(unsigned index, Lookup lookup, native_ui::Canvas &out) {
    if(index>=8) return false;
    int bw=0,top=4096,bottom=-4096;
    for(auto c:names[index]) {
        const auto *g=lookup(c);
        if(!g || !g->width || !g->height || g->width>384 || g->height>384 ||
           g->alpha.size()!=std::size_t(g->width)*g->height || g->y < -384 || g->y>384) return false;
        bw+=int(g->width)+4; top=std::min(top,g->y);bottom=std::max(bottom,g->y+int(g->height));
    }
    bw-=4;const int bh=bottom-top;
    if(bw<=0 || bw>2048 || bh<=0 || bh>768) return false;
    std::vector<std::uint8_t> body(std::size_t(bw)*bh);int pen=0;
    for(auto c:names[index]) {
        const auto *g=lookup(c);
        for(unsigned y=0;y<g->height;++y) for(unsigned x=0;x<g->width;++x)
            body[std::size_t(int(y)+g->y-top)*bw+pen+x]=g->alpha[std::size_t(y)*g->width+x];
        pen+=int(g->width)+4;
    }
    // Uniform 13/24 resampling, never horizontal squeezing. Keep one logical
    // pixel outline after reduction so small battle captions remain legible.
    const int sw=int(std::lround(bw*13./24)),sh=int(std::lround(bh*13./24));
    const int w=sw+8,h=sh+8,cw=256,ch=72;
    if(w>cw-8 || h>ch-4) return false;
    std::vector<std::uint8_t> ink(std::size_t(w)*h);
    // Area sampling preserves small counters and avoids ringing/alpha overshoot.
    for(int y=0;y<sh;++y) for(int x=0;x<sw;++x) {
        const double x0=double(x)*bw/sw,x1=double(x+1)*bw/sw,y0=double(y)*bh/sh,y1=double(y+1)*bh/sh;
        double sum=0;
        for(int sy=int(y0);sy<std::ceil(y1);++sy) for(int sx=int(x0);sx<std::ceil(x1);++sx) {
            const double weight=(std::min(x1,double(sx+1))-std::max(x0,double(sx)))*(std::min(y1,double(sy+1))-std::max(y0,double(sy)));
            if(sx<bw && sy<bh) sum+=weight*body[std::size_t(sy)*bw+sx];
        }
        ink[std::size_t(y+4)*w+x+4]=std::uint8_t(std::clamp(std::lround(sum/((x1-x0)*(y1-y0))),0l,255l));
    }
    native_ui::Canvas canvas;canvas.width=64;canvas.height=18;canvas.raster_scale=4;
    canvas.rgba.assign(cw*ch,0);const int ox=(cw-w)/2,oy=(ch-h)/2;
    for(int y=0;y<h;++y) for(int x=0;x<w;++x) {
        unsigned rim=0;
        for(int dy=-4;dy<=4;++dy) for(int dx=-4;dx<=4;++dx)
            if(x+dx>=0 && x+dx<w && y+dy>=0 && y+dy<h)
                rim=std::max(rim,unsigned(ink[std::size_t(y+dy)*w+x+dx]));
        const unsigned a=ink[std::size_t(y)*w+x],remain=(rim*(255-a)+127)/255,alpha=a+remain;
        if(!alpha) continue;
        const unsigned v=unsigned(std::lround(246-100*std::clamp(double(y-4)/std::max(1,sh-1),0.,1.)));
        const auto channel=[&](unsigned fill,unsigned edge){return (fill*a+edge*remain+alpha/2)/alpha;};
        canvas.rgba[std::size_t(y+oy)*cw+x+ox]=channel(v,24)|(channel(v,28)<<8)|(channel(std::min(255u,v+8),40)<<16)|(((alpha*128+127)/255)<<24);
    }
    out=std::move(canvas);return true;
}
}
