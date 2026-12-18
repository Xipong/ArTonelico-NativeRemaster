#pragma once
#include "../native/at1_text_renderer.hpp"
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

// Dense reference painters for comparison with the submitted glyph geometry.
namespace native_ui=at1::native_ui;
namespace ui_coordinates=at1::ui_coordinates;
inline bool paint_label(std::u32string_view text, native_ui::LabelRole role, int x16, int y16, ui_coordinates::source::Rect clip,
                        std::uint32_t rgb, unsigned opacity, native_ui::LabelRaster raster, native_ui::Canvas &out, int fixed_cell16=0) {
    namespace source=ui_coordinates::source;
    constexpr int scale=native_ui::label_raster_density, sample=native_ui::label_font_units/scale;
    native_ui::LabelLayout layout;
    if (rgb>0xffffff || opacity>128 ||
        !at1::text_renderer::layout_label(text,role,x16,y16,clip,raster,layout,fixed_cell16)) return false;
    if (!opacity || !layout.count) { out={};return true; }
    const auto b=layout.bounds;
    native_ui::Canvas next{b.left,b.top,unsigned(b.right-b.left),unsigned(b.bottom-b.top),{},scale};
    const auto stride=next.width*scale;
    next.rgba.resize(std::size_t(stride)*next.height*scale);
    for (unsigned i=0;i<layout.count;++i) {
        const auto &p=layout.glyphs[i];
        const auto &b=p.glyph.ink;
        const int gx=p.x,gy=p.y;
        const auto first=[&](int start,int edge) {return int(source::ceil_div(start+edge*layout.cell-sample/2,sample));};
        for (int row=first(gy,b.y0);row<first(gy,b.y1);++row) {
            const int sy=(row*sample+sample/2-gy)/layout.cell;
            for (int col=first(gx,b.x0);col<first(gx,b.x1);++col) {
                const int sx=(col*sample+sample/2-gx)/layout.cell;
                const auto a=((*p.glyph.tile)[sy*48+sx/2]>>(4*(sx&1)))&15u;
                auto &pixel=next.rgba[row*stride+col];
                pixel=std::max(pixel,a?rgb|(((a*opacity+7)/15)<<24):0u);
            }
        }
    }
    out=std::move(next);
    return true;
}

// One source-bound name plate: keep the authentic 1px white ring and the
// TIM-derived fill, then fade the complete ink once. The undilated fill is
// the ordinary high-outline label canvas. Do not grow the authored header.
inline bool outline_name(native_ui::Canvas &out, ui_coordinates::source::Rect clip, unsigned opacity) {
    constexpr int radius=1, scale=4;
    if(!valid(out) || out.raster_scale!=scale || out.glyph_mode || out.ink || opacity>128 ||
       out.x-radius<clip.left || out.y-radius<clip.top ||
       out.x+int(out.width)+radius>clip.right || out.y+int(out.height)+radius>clip.bottom) return false;
    native_ui::Canvas next{out.x-radius,out.y-radius,out.width+2*radius,out.height+2*radius,{},scale};
    const int stride=int(next.width)*scale, old_stride=int(out.width)*scale;
    const int old_rows=int(out.height)*scale;
    next.rgba.resize(std::size_t(stride)*next.height*scale);
    if(!valid(next)) return false;
    for(int y=0;y<old_rows;++y) for(int x=0;x<old_stride;++x) {
        const auto fill=out.rgba[y*old_stride+x];
        if(!(fill>>24)) continue;
        for(int dy=0;dy<=2;++dy) for(int dx=0;dx<=2;++dx) {
            auto &sample=next.rgba[(y+dy*scale)*stride+x+dx*scale];
            sample=std::max(sample,(fill&0xff000000u)|0x00ffffffu);
        }
    }
    for(int y=0;y<int(next.height)*scale;++y) for(int x=0;x<stride;++x) {
        auto &sample=next.rgba[y*stride+x];
        const unsigned bound=sample>>24;
        if(!bound) continue;
        const int sx=x-scale,sy=y-scale;
        const auto fill=sx>=0 && sx<old_stride && sy>=0 && sy<old_rows ? out.rgba[sy*old_stride+sx] : 0;
        const unsigned a=fill>>24;
        // The outline owns the outer coverage; colour occupies the fraction
        // of that coverage measured by the undilated glyph stencil.
        unsigned rgb=0;
        for(unsigned shift=0;shift<24;shift+=8)
            rgb|=(((fill>>shift&255)*a+255*(bound-a)+bound/2)/bound)<<shift;
        const auto alpha=(bound*opacity+64)/128;
        sample=alpha ? rgb|(alpha<<24) : 0;
    }
    out=std::move(next);
    return true;
}

inline bool paint(std::span<const native_ui::Quad> quads, unsigned opacity, native_ui::Canvas &out) {
    if (!valid(out) || out.glyph_mode || out.ink || opacity > 128 || quads.size() > 540) return false;
    for (const auto &q : quads)
        if (!valid_quad(q,out.width,out.height)) return false;
    std::fill(out.rgba.begin(), out.rgba.end(), 0);
    // CPU oracle samples the selected immutable 24px or 96px source.
    // Source metrics remain logical; raster density never changes anchors.
    const int scale = int(out.raster_scale);
    for (const auto &q : quads) {
        const int side = q.glyph.high ? 96 : 24;
        const auto *tile = q.glyph.high ? q.glyph.high->data() : q.glyph.alpha4.data();
        const auto first=ui_coordinates::source::ceil_div(origin24(q)*scale,24);
        const auto last=ui_coordinates::source::ceil_div(right24(q)*scale,24);
        for (int y=0;y<q.size*scale;++y) for (auto x=first;x<last;++x) {
            const auto sx=(x*24-origin24(q)*scale)*side/(q.size*24*scale);
            const auto sy=y*side/(q.size*scale);
            const auto a=((tile[sy*(side/2)+sx/2]>>((sx&1)*4))&15)*opacity/15;
            auto &pixel=out.rgba[(q.y*scale+y)*(out.width*scale)+x];
            // Match the atlas renderer's max-coverage rule for overlapping ink.
            if (a>(pixel>>24)) pixel=0x00ffffffu|(a<<24);
        }
    }
    return true;
}
} // namespace ink_reference
