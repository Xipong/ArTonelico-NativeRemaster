#pragma once
// Independent lattice-integration oracle. Shader uses rectangle intersections;
// reference enumerates unit-area cells in the common integer coordinate grid.
#include "at1_native_ui.hpp"
#include <stdexcept>
namespace native_ui_samples {
using at1::native_ui::Canvas;
inline std::uint32_t sample(const Canvas &c, unsigned pixel, unsigned k, unsigned scale) {
    const auto r = c.raster_scale, px = pixel % c.width, py = pixel / c.width;
    const auto sx = k % scale, sy = k / scale;
    const auto texel = [&](unsigned x, unsigned y) {
        return c.rgba[(py * r + y) * c.width * r + px * r + x];
    };
    if (scale % r == 0) return texel((sx * r + r / 2.0) / scale, (sy * r + r / 2.0) / scale);
    unsigned alpha = 0, rgb[3]{};
    for (unsigned y = 0; y < r; ++y) for (unsigned x = 0; x < r; ++x) {
        const auto p = texel((sx * r + x) / scale, (sy * r + y) / scale);
        const auto a = p >> 24;
        alpha += a;
        for (unsigned ch = 0; ch < 3; ++ch) rgb[ch] += ((p >> (ch * 8)) & 255) * a;
    }
    const auto a = (alpha + r * r / 2) / (r * r);
    if (!a) return 0;
    auto out = a << 24;
    for (unsigned ch = 0; ch < 3; ++ch) out |= ((rgb[ch] + alpha / 2) / alpha) << (ch * 8);
    return out;
}
inline Canvas grid(unsigned density, unsigned pattern) {
    Canvas c{62, 30, 3, 3, std::vector<std::uint32_t>(9 * density * density), density};
    for (unsigned y = 0; y < c.height * density; ++y)
    for (unsigned x = 0; x < c.width * density; ++x) {
        unsigned a = (x * 29 + y * 43) % 129;
        unsigned rgb = ((x * 57 + y * 23) & 255) | (((x * 11 + y * 97) & 255) << 8) |
                       (((x * 79 + y * 37) & 255) << 16);
        if (pattern == 1) { a = (x + y) % 2 ? 128 : 0; rgb = a ? 0xffffff : 0x0000ff; }
        if (pattern == 2) { a = 0; rgb = 0xffffff; } // transparent hidden RGB must never leak
        if (pattern == 3) { a = 128; } // every true dense texel observable at matching scale
        if (pattern == 4) { a = x % density == density - 1 && y % density == density - 1 ? 128 : 0; rgb = 0xffffff; }
        c.rgba[y * c.width * density + x] = rgb | (a << 24);
    }
    return c;
}
}

namespace native_ui_samples {

// Independent dense paint remains the oracle for the GPU command transport.
inline at1::native_ui::Canvas glyph_grid(unsigned density, unsigned pattern) {
    namespace ui = at1::native_ui;
    ui::Canvas c{62,30,29,28,{},density}; c.glyph_mode=true;
    c.glyph_opacity = pattern == 0 ? 0 : pattern == 1 ? 1 : pattern == 2 ? 64 : 128;
    for (unsigned i=0;i<4;++i) {
        ui::Quad q; q.x = i==1 ? 14 : i==2 ? 7 : 0; q.y = i==3 ? 14 : i==2 ? 7 : 0;
        // Integer and fractional origins, including a trailing partial cell.
        // The independent painter sees the same exact geometry as the shader.
        q.fraction24 = pattern == 4 ? 0 : (i*7+pattern*5)%24;
        for (unsigned j=0;j<288;++j) q.glyph.alpha4[j] = pattern==4 ? 0xff : std::uint8_t((j*37+i*19)^0xa5);
        if (i==3) q.glyph = c.glyphs[0].glyph; // shared atlas tile
        c.glyphs.push_back(q);
    }
    return c;
}
}

namespace native_ui_samples {
// Independent unit-cell integration, not the shader's rectangle intersections.
inline unsigned affine_sample(const Canvas &c, unsigned dx, unsigned dy, unsigned k, unsigned scale) {
    const int d=int(c.raster_scale);
    const int lx=int(dx*scale+k%scale)*4*d-(320+3*c.x)*d*int(scale);
    const int ly=int(dy*scale+k/scale)*d;
    unsigned sum=0;
    for (int yy=0;yy<d;++yy) for(int xx=0;xx<4*d;++xx) {
        const int nx=lx+xx, ny=ly+yy;
        if(nx<0 || ny<0) continue;
        const unsigned sx=unsigned(nx)/(3*scale), sy=unsigned(ny)/scale;
        if(sx<c.width*d && sy<c.height*d) sum+=c.rgba[sy*c.width*d+sx]>>24;
    }
    const unsigned area=4*d*d, a=(sum+area/2)/area;
    return a ? 0x00ffffffu | (a<<24) : 0;
}
}

namespace native_ui_samples {
// Independent source-driven area oracle. Production walks destination samples
// and atlas spatial references; here each 96px source cell distributes its exact
// rectangular coverage into the output lattice, without using tile metadata.
inline std::vector<unsigned> direct_samples(const Canvas &c, unsigned scale) {
    using I=std::int64_t;
    const I ux=c.wide_pc?64:48, uy=48;
    const I tx=at1::native_ui::target_x(c), width=at1::native_ui::target_width(c);
    const I sw=width*scale, sh=I(c.height)*scale;
    std::vector<I> coverage(std::size_t(sw*sh));
    const auto floor_div=[](I n,I d){return n/d-(n%d<0);};
    for(const auto &q:c.glyphs) {
        const I ox=((c.wide_pc?5120:0)+48*I(c.x+q.x)+2*q.fraction24)*scale-tx*scale*ux;
        const I oy=I(q.y)*48*scale;
        for(I y=0;y<96;++y)for(I x=0;x<96;++x) {
            const I a=((*q.glyph.high)[std::size_t(y*48+x/2)]>>((x&1)*4))&15;
            if(!a)continue;
            const I x0=ox+x*7*scale,x1=x0+7*scale,y0=oy+y*7*scale,y1=y0+7*scale;
            for(I dy=std::max<I>(0,floor_div(y0,uy));dy<std::min(sh,(y1+uy-1)/uy);++dy)
            for(I dx=std::max<I>(0,floor_div(x0,ux));dx<std::min(sw,(x1+ux-1)/ux);++dx) {
                const I area=(std::min(x1,(dx+1)*ux)-std::max(x0,dx*ux))*(std::min(y1,(dy+1)*uy)-std::max(y0,dy*uy));
                coverage[std::size_t(dy*sw+dx)]+=a*area;
            }
        }
    }
    std::vector<unsigned> out(std::size_t(width*c.height*scale*scale));
    const I area=ux*uy*15;
    for(I y=0;y<sh;++y)for(I x=0;x<sw;++x) {
        const auto a=unsigned((coverage[std::size_t(y*sw+x)]*c.glyph_opacity+area/2)/area);
        if(a>128)throw std::runtime_error("direct oracle overlapping ink");
        const auto at=((y/scale)*width+x/scale)*scale*scale+(y%scale)*scale+x%scale;
        out[std::size_t(at)]=a?0xffffffu|(a<<24):0;
    }
    return out;
}
}
