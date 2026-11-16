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
    ui::Canvas c{62,30,28,28,{},density}; c.glyph_mode=true;
    c.glyph_opacity = pattern == 0 ? 0 : pattern == 1 ? 1 : pattern == 2 ? 64 : 128;
    for (unsigned i=0;i<4;++i) {
        ui::Quad q; q.x = i==1 ? 14 : i==2 ? 7 : 0; q.y = i==3 ? 14 : i==2 ? 7 : 0;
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
