#pragma once
#include "../native/at1_native_ui.hpp"
#include <cassert>

// Independent CPU sample oracle for test fixtures only. Production submits
// immutable glyph instances; this function is never linked into the PLAYER.
namespace ink_reference {
inline at1::native_ui::Canvas raster(const at1::native_ui::Canvas &input) {
    namespace ui=at1::native_ui;
    if(!input.ink)return input;
    assert(ui::valid(input));
    auto out=input;out.ink.reset();out.ink_opacity=128;
    const int w=int(input.width)*4,h=int(input.height)*4;
    out.rgba.assign(std::size_t(w)*h,0);
    const auto kind=input.ink->mode;
    const auto opacity=kind==ui::OutlineMode::speaker?128u:input.ink_opacity;
    constexpr int step=384,area=step*step;
    const auto ceil=[](int x){return int(at1::ui_coordinates::source::ceil_div(x,step));};
    const auto floor=[](int x){return int(at1::ui_coordinates::source::floor_div(x,step));};
    for(const auto &g:input.ink->glyphs) {
        const auto texel=[&](int sx,int sy) {
            return unsigned(((*g.tile)[sy*48+sx/2]>>(4*(sx&1)))&15u);
        };
        if(kind==ui::OutlineMode::area) {
            const int left=g.x+int(g.x0)*g.cell_x,top=g.y+int(g.y0)*g.cell_y;
            const int right=g.x+int(g.x1)*g.cell_x,bottom=g.y+int(g.y1)*g.cell_y;
            for(int y=std::max(0,floor(top));y<std::min(h,ceil(bottom));++y)
                for(int x=std::max(0,floor(left));x<std::min(w,ceil(right));++x) {
                    const int lx=std::max(x*step,left)-g.x,rx=std::min((x+1)*step,right)-g.x;
                    const int ly=std::max(y*step,top)-g.y,ry=std::min((y+1)*step,bottom)-g.y;
                    unsigned coverage=0;
                    for(int sy=ly/g.cell_y;sy<(ry+g.cell_y-1)/g.cell_y;++sy) {
                        const int wy=std::min(ry,(sy+1)*g.cell_y)-std::max(ly,sy*g.cell_y);
                        for(int sx=lx/g.cell_x;sx<(rx+g.cell_x-1)/g.cell_x;++sx) {
                            const int wx=std::min(rx,(sx+1)*g.cell_x)-std::max(lx,sx*g.cell_x);
                            coverage+=texel(sx,sy)*unsigned(wx*wy);
                        }
                    }
                    const auto a=(coverage*(g.rgba>>24)+15*area/2)/(15*area);
                    auto &p=out.rgba[y*w+x];
                    if(a && a>=p>>24)p=(g.rgba&0xffffffu)|(a<<24);
                }
        } else {
            const int left=g.x+int(g.x0)*g.cell_x,top=g.y+int(g.y0)*g.cell_y;
            const int right=g.x+int(g.x1)*g.cell_x,bottom=g.y+int(g.y1)*g.cell_y;
            for(int y=std::max(0,ceil(top-step/2));y<std::min(h,ceil(bottom-step/2));++y)
                for(int x=std::max(0,ceil(left-step/2));x<std::min(w,ceil(right-step/2));++x) {
                    const auto a=texel((x*step+step/2-g.x)/g.cell_x,(y*step+step/2-g.y)/g.cell_y);
                    auto &p=out.rgba[y*w+x];
                    if(a)p=std::max(p,input.ink_rgb|(((a*opacity+7)/15)<<24));
                }
        }
    }
    if(kind==ui::OutlineMode::speaker) {
        const auto fill=out.rgba;
        for(int y=0;y<h;++y)for(int x=0;x<w;++x) {
            const auto p=fill[y*w+x];const auto a=p>>24;
            unsigned bound=a;
            for(int dy:{-4,0,4})for(int dx:{-4,0,4})
                if(x+dx>=0 && x+dx<w && y+dy>=0 && y+dy<h)
                    bound=std::max(bound,fill[(y+dy)*w+x+dx]>>24);
            const auto alpha=(bound*input.ink_opacity+64)/128;
            if(!alpha){out.rgba[y*w+x]=0;continue;}
            unsigned rgb=0;
            for(unsigned shift:{0u,8u,16u})
                rgb|=(((p>>shift&255u)*a+255*(bound-a)+bound/2)/bound)<<shift;
            out.rgba[y*w+x]=rgb|(alpha<<24);
        }
    }
    return out;
}
}
