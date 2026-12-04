#include "../../native/at1_text_renderer.hpp"
// Native geometry/alpha and exact hardware-boundary admission, no game/GPU.
#include "at1_native_ui.hpp"
#include <array>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>
using namespace at1::native_ui;
namespace {
unsigned checks = 0;
void check(bool value) { ++checks; if (!value) throw std::runtime_error("native UI check " + std::to_string(checks)); }
bool glyph(char32_t c, Glyph &out) {
    if (c == U'!') return false;
    out.advance = c == U'W' ? 24 : 12;
    if (c != U' ') out.alpha4.fill(0xf0); // alternating transparent/full coverage
    return true;
}
}
int main() {
  try {
    std::vector<Quad> quads;
    check(at1::text_renderer::line(U"ПК W", 12, 6, glyph, quads));
    const auto old = quads.size();
    check(!at1::text_renderer::line(U"!", 0, 0, glyph, quads) && old == quads.size());
    check(!at1::text_renderer::line(U"WWWW", 608, 0, glyph, quads) && old == quads.size());
    check(!at1::text_renderer::line(U"W", 0, 435, glyph, quads));
    for (int extreme : {std::numeric_limits<int>::min(), std::numeric_limits<int>::max()}) {
        check(!at1::text_renderer::line(U"W", extreme, 0, glyph, quads) && old == quads.size());
        check(!at1::text_renderer::line(U"W", 0, extreme, glyph, quads) && old == quads.size());
    }
    // Reference positions are in font metric units; no per-glyph rounding is
    // allowed before the raster consumer sees the complete proportional line.
    std::vector<Quad> fractional;
    const auto proportional=+[](char32_t c,Glyph &g){g.advance=int(c);return true;};
    std::u32string metrics;
    for(int i=0;i<48;++i)metrics+=char32_t(1+i%13);
    check(at1::text_renderer::line(metrics,3,6,proportional,fractional));
    int expected=3*24;
    for(unsigned i=0;i<metrics.size();++i) {
        check(origin24(fractional[i])==expected && fractional[i].fraction24<24);
        expected+=std::max(24,int(metrics[i])*14);
    }
    const auto count=fractional.size();
    check(!at1::text_renderer::line(std::u32string(2,char32_t(2)),625,6,proportional,fractional) && fractional.size()==count);
    Canvas canvas{179, 52, 432, 268, std::vector<std::uint32_t>(432 * 268)};
    check(canvas.raster_scale == 1); // existing aggregate layout/default unchanged
    check(valid(canvas) && at1::text_renderer::paint(quads, 128, canvas));
    check(canvas.rgba[6 * 432 + 12] == 0);
    check(canvas.rgba[6 * 432 + 13] == 0x80ffffff);
    check(at1::text_renderer::paint(quads, 0, canvas));
    check(std::all_of(canvas.rgba.begin(), canvas.rgba.end(), [](auto p) { return p == 0; }));
    check(at1::text_renderer::paint(quads, 64, canvas));
    check(canvas.rgba[6 * 432 + 13] == 0x40ffffff);
    const auto snapshot = canvas.rgba;
    // Whole-canvas byte oracle for the pre-density 24px -> 14px path.
    std::vector<std::uint32_t> legacy(432 * 268);
    for (const auto &q : quads) for (int y = 0; y < 14; ++y) for (int x = 0; x < 14; ++x) {
        const auto sx = x * 24 / 14, sy = y * 24 / 14;
        const unsigned a = ((q.glyph.alpha4[sy * 12 + sx / 2] >> ((sx & 1) * 4)) & 15) * 64 / 15;
        auto &p = legacy[(q.y + y) * 432 + q.x + x];
        if (a > (p >> 24)) p = 0xffffff | (a << 24);
    }
    check(snapshot == legacy);
    auto invalid = quads; invalid[0].size = 25;
    check(!at1::text_renderer::paint(invalid, 128, canvas) && canvas.rgba == snapshot);
    check(!at1::text_renderer::paint(quads, 129, canvas) && canvas.rgba == snapshot);
    for (int extreme : {std::numeric_limits<int>::min(), std::numeric_limits<int>::max()}) {
        invalid = quads; invalid[0].x = extreme;
        check(!at1::text_renderer::paint(invalid, 64, canvas) && canvas.rgba == snapshot);
        invalid = quads; invalid[0].y = extreme;
        check(!at1::text_renderer::paint(invalid, 64, canvas) && canvas.rgba == snapshot);
    }
    check(blend(0, 0xdeadbeef) == 0xdeadbeef);
    check(blend(0x80ffffff, 0x12408020) == 0x80ffffff);
    check(blend(0x40000000, 0x12ffffff) == 0x407f7f7f); // negative floor, not / truncation
    check(blend(0x40ffffff, 0x12000000) == 0x407f7f7f);
    CanvasTarget target{101,640,448,0,0,639,319,false};
    check(!target.refusal(canvas) && target.intersects(canvas));
    auto outside=target;
    outside.left=630;
    check(!outside.intersects(canvas));
    auto small=target;
    small.width=canvas.x+canvas.width-1;
    check(small.refusal(canvas)!=nullptr);
    check(CanvasTarget{}.refusal(canvas)!=nullptr);
    for (unsigned density : {1u, 2u, 4u}) {
        Canvas dense{0, 0, 432, 268, std::vector<std::uint32_t>(432 * 268 * density * density), density};
        check(valid(dense)); // PC page keeps its existing logical area/density
        check(!target.refusal(dense));
        check(at1::text_renderer::paint(quads, 64, dense));
        check(dense.rgba[(6 * density) * (432 * density) + 13 * density] == 0x40ffffff);
        const auto saved = dense.rgba;
        check(!at1::text_renderer::paint(invalid, 64, dense) && dense.rgba == saved);
        dense.rgba.back() = 0x81000000;
        check(target.refusal(dense)!=nullptr);
        dense.rgba.back() = 0;
        dense.rgba.pop_back(); check(!valid(dense));
        dense.rgba.push_back(0); dense.rgba.push_back(0); check(!valid(dense));
    }
    for (unsigned density : {0u, 3u, 5u, 0xffffffffu}) {
        auto bad = canvas; bad.raster_scale = density;
        const auto pixels = bad.rgba;
        check(!valid(bad));
        check(!at1::text_renderer::paint(quads, 128, bad) && bad.rgba == pixels);
        check(target.refusal(bad)!=nullptr);
    }
    for (unsigned axis = 0; axis < 4; ++axis) {
        Canvas bad{0, 0, 1, 1, {0}};
        if (axis == 0) { bad.width = 641; bad.rgba.resize(641); }
        if (axis == 1) { bad.height = 449; bad.rgba.resize(449); }
        if (axis == 2) bad.width = 0xffffffffu;
        if (axis == 3) bad.height = 0xffffffffu;
        check(!valid(bad));
    }
    target.bottom=447;
    for (unsigned density : {1u, 2u, 4u}) {
        Canvas full{0,0,640,448,std::vector<std::uint32_t>(640*448*density*density),density};
        full.rgba.back()=0x80ffffff;
        check(valid(full) && !target.refusal(full));
        check(target.intersects(full));
        full.rgba.pop_back();check(!valid(full));
    }
    Canvas edge{2047, 2047, 1, 1, std::vector<std::uint32_t>(16), 4};
    check(valid(edge)); ++edge.x; check(!valid(edge)); --edge.x; ++edge.y; check(!valid(edge));
    std::cout << "{\"checks\":" << checks << ",\"game_launched\":false}\n";
  } catch (const std::exception &e) { std::cerr << e.what() << '\n'; return 1; }
}
