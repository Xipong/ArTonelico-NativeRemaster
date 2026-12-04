#pragma once
#include "render/gpu/gpu.hpp"
#include "at1_hud_source.hpp"
#include "at1_native_ui.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <string>
#include <vector>

namespace fixture {
using namespace ps2::renderer;
namespace ui=at1::window_ui;
namespace coordinates=at1::ui_coordinates;
namespace provenance=at1::hud_source;
using Pair=provenance::Pair;
using Pixels=std::vector<std::uint32_t>;
using Bytes=std::vector<std::uint8_t>;
unsigned checks=0,scenarios=0;
std::string scenario;
void check(bool value,const char *message) {
    ++checks;
    if(!value)throw std::runtime_error(scenario+": "+message);
}
void near(double actual,double expected,const char *message) {
    check(std::abs(actual-expected)<1e-8,message);
}
void begin(const char *name) {scenario=name;++scenarios;}
const coordinates::DisplayMetrics display{1280,720,1920,1080,41};
std::uint64_t xyz(double x,double y,unsigned z=17) {
    return std::uint64_t(std::llround((1728+x)*16))|
        (std::uint64_t(std::llround((1824+y)*16))<<16)|(std::uint64_t(z)<<32);
}
Pair pair(double x0=500,double y0=100,double x1=508,double y1=104,
          double ax0=455,double ax1=461) {
    provenance::Vertex a,b;
    a.owner=b.owner=0x1db6c0;a.family=b.family=provenance::Family::encounter;
    a.frame=b.frame=11;a.epoch=b.epoch=7;a.display=b.display=display;
    a.original=xyz(x0,y0);b.original=xyz(x1,y1);
    a.actual=xyz(ax0,y0);b.actual=xyz(ax1,y1);
    return {a,b};
}
std::array<Vertex,2> vertices(const Pair &p,double u0=.5,double v0=.5,double u1=8.5,double v1=4.5,
                             std::uint32_t rgba=0x80808080) {
    std::array<Vertex,2> result{};
    const std::array points{p.first.actual,p.second.actual};
    const std::array us{u0,u1},vs{v0,v1};
    for(unsigned i=0;i<2;++i) {
        auto &v=result[i];v.x=unsigned(points[i])&65535;v.y=unsigned(points[i]>>16)&65535;v.z=unsigned(points[i]>>32);
        v.u=unsigned(std::llround(us[i]*16));v.v=unsigned(std::llround(vs[i]*16));
        v.r=std::uint8_t(rgba);v.g=std::uint8_t(rgba>>8);v.b=std::uint8_t(rgba>>16);v.a=std::uint8_t(rgba>>24);
    }
    return result;
}
std::uint64_t scissor(unsigned left=0,unsigned top=0,unsigned right=639,unsigned bottom=447) {
    return left|(std::uint64_t(right)<<16)|(std::uint64_t(top)<<32)|(std::uint64_t(bottom)<<48);
}
std::uint64_t tex0(unsigned psm=PSMCT32,unsigned tw=3,unsigned th=2,unsigned bp=256,unsigned cbp=1024) {
    return bp|(std::uint64_t(std::max(1u,(1u<<tw)/64))<<14)|(std::uint64_t(psm)<<20)|
        (std::uint64_t(tw)<<26)|(std::uint64_t(th)<<30)|(1ull<<34)|(std::uint64_t(cbp)<<37);
}
State state(bool textured=true) {
    State s{};s.prim=textured?0x156:0x46;s.colclamp=1;s.texa=0x8000000080ull;
    auto &c=s.ctx[0];c.tex0=tex0();c.xyoffset=1728*16ull|(1824*16ull<<32);
    c.frame=(10ull<<16)|(1ull<<24);c.alpha=0x44;c.zbuf=1ull<<32;c.scissor=scissor();
    c.native_color=1;c.native_depth=2;c.native_width=640;c.native_height=448;
    return s;
}
at1::native_ui::Canvas dense(const Pair &p) {
    at1::native_ui::Canvas c;c.x=455;c.y=100;c.width=48;c.height=18;c.raster_scale=4;
    c.rgba=Pixels(c.width*c.height*16,0x40553311);c.rgba.front()=0x00112233;
    const auto xy=[](std::uint64_t value) {
        return std::array{int(value&65535u)-1728*16,int((value>>16)&65535u)-1824*16};
    };
    const auto from=xy(p.first.actual),to=xy(p.second.actual);
    c.source_paint=at1::native_ui::SourcePaint{from[0],from[1],to[0],to[1],unsigned(p.first.actual>>32),64};
    return c;
}
}
