#include "../../native/at1_text_renderer.hpp"
// Native geometry/alpha and exact hardware-boundary admission, no game/GPU.
#include "at1_native_ui.hpp"
#include "at1_native_ui_bridge.hpp"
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
    check(!at1::text_renderer::line(U"WWWW", 400, 0, glyph, quads) && old == quads.size());
    check(!at1::text_renderer::line(U"W", 0, 255, glyph, quads));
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
    check(!at1::text_renderer::line(std::u32string(2,char32_t(2)),417,6,proportional,fractional) && fractional.size()==count);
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
    ps2::gs::State state{}; state.prmodecont = 1;
    constexpr std::uint64_t color_resource = 101, depth_resource = 102;
    state.ctx[0].native_color = color_resource;
    state.ctx[0].native_depth = depth_resource;
    state.ctx[0].native_width = 640;
    state.ctx[0].native_height = 448;
    state.ctx[0].xyoffset = (1728 * 16ull) | ((1824 * 16ull) << 32);
    state.ctx[0].scissor = 639ull << 16 | 319ull << 48;
    ps2::gs::gpu::native_ui_bridge::Target target;
    const auto target_values = [](const ps2::gs::gpu::native_ui_bridge::Target &value) {
        return std::array<std::uint64_t, 9>{value.color_resource, value.depth_resource,
            value.width, value.height, value.left, value.top, value.right, value.bottom, value.psm};
    };
    check(ps2::gs::gpu::native_ui_bridge::admit(state, canvas, target));
    check(target.color_resource == color_resource && target.depth_resource == depth_resource);
    check(target.width == 640 && target.height == 448 && target.left == 0 && target.top == 0 &&
          target.right == 639 && target.bottom == 319);
    check(target.psm == ps2::gs::PSMCT32);
    check(target_x(canvas) == 179 && target_width(canvas) == 432);
    state.ctx[0].frame |= 1ull << 24;
    check(ps2::gs::gpu::native_ui_bridge::admit(state, canvas, target));
    check(target.psm == ps2::gs::PSMCT24 && target.color_resource == color_resource &&
          target.depth_resource == depth_resource && target.width == 640 && target.height == 448);
    state.ctx[0].frame &= ~(1ull << 24);
    for (unsigned kind = 0; kind < 13; ++kind) {
        auto bad = state; auto picture = canvas;
        if (kind == 0) bad.ctx[0].frame |= 2ull << 24; // UI target supports CT32/CT24
        if (kind == 1) bad.ctx[0].frame |= 1ull << 32;
        if (kind == 2) bad.scanmsk = 1;
        if (kind == 3) bad.ctx[0].xyoffset += 1;
        if (kind == 4) bad.ctx[0].native_color = 0;
        if (kind == 5) bad.ctx[0].native_width = canvas.x + canvas.width - 1;
        if (kind == 6) picture.rgba[0] = 0x81000000;
        if (kind == 7) picture.rgba.pop_back();
        if (kind == 8) bad.ctx[0].scissor |= 700;
        if (kind == 9) picture.x = -1;
        if (kind == 10) bad.ctx[0].native_width = 0;
        if (kind == 11) bad.ctx[0].native_height = 0;
        if (kind == 12) bad.ctx[0].native_height = canvas.y + canvas.height - 1;
        target = {1, 2, 3, 4, 5, 6, 7, 8, ps2::gs::PSMCT24};
        const auto before = target_values(target);
        const char *reason=nullptr;
        check(!ps2::gs::gpu::native_ui_bridge::admit(bad, picture, target,&reason));
        const char *expected[]={"framebuffer-format","framebuffer-write-mask","scanline-mask","coordinate-origin",
            "missing-native-surface","surface-bounds","opacity-domain","invalid-canvas","empty-scissor",
            "invalid-canvas","missing-native-surface","missing-native-surface","surface-bounds"};
        check(reason && !std::strcmp(reason,expected[kind]));
        check(target_values(target) == before);
    }
    // The original glyph packet writes CTXT=0. The previous decorative draw's
    // PRIM must never redirect this UI into context1's unrelated framebuffer.
    const auto source_context = state.ctx[0];
    state.ctx[1] = source_context;
    state.ctx[1].native_color = 201;
    state.ctx[1].native_depth = 202;
    state.prim = 1 << 9;
    check(ps2::gs::gpu::native_ui_bridge::admit(state, canvas, target));
    check(target.color_resource == color_resource && target.depth_resource == depth_resource);
    state.ctx[0] = {};
    check(!ps2::gs::gpu::native_ui_bridge::admit(state, canvas, target));
    state.ctx[0] = source_context; state.prmodecont = 0; state.prmode = 1 << 9;
    check(!ps2::gs::gpu::native_ui_bridge::admit(state, canvas, target));
    state.prmodecont = 1;
    for (unsigned density : {1u, 2u, 4u}) {
        Canvas dense{0, 0, 432, 268, std::vector<std::uint32_t>(432 * 268 * density * density), density};
        check(valid(dense)); // PC page keeps its existing logical area/density
        check(ps2::gs::gpu::native_ui_bridge::admit(state, dense, target));
        check(at1::text_renderer::paint(quads, 64, dense));
        check(dense.rgba[(6 * density) * (432 * density) + 13 * density] == 0x40ffffff);
        const auto saved = dense.rgba;
        check(!at1::text_renderer::paint(invalid, 64, dense) && dense.rgba == saved);
        dense.rgba.back() = 0x81000000;
        check(!ps2::gs::gpu::native_ui_bridge::admit(state, dense, target));
        dense.rgba.back() = 0;
        dense.rgba.pop_back(); check(!valid(dense));
        dense.rgba.push_back(0); dense.rgba.push_back(0); check(!valid(dense));
    }
    for (unsigned density : {0u, 3u, 5u, 0xffffffffu}) {
        auto bad = canvas; bad.raster_scale = density;
        const auto pixels = bad.rgba;
        check(!valid(bad));
        check(!at1::text_renderer::paint(quads, 128, bad) && bad.rgba == pixels);
        check(!ps2::gs::gpu::native_ui_bridge::admit(state, bad, target));
    }
    for (unsigned axis = 0; axis < 4; ++axis) {
        Canvas bad{0, 0, 1, 1, {0}};
        if (axis == 0) { bad.width = 641; bad.rgba.resize(641); }
        if (axis == 1) { bad.height = 449; bad.rgba.resize(449); }
        if (axis == 2) bad.width = 0xffffffffu;
        if (axis == 3) bad.height = 0xffffffffu;
        check(!valid(bad));
    }
    state.ctx[0].scissor = 639ull << 16 | 447ull << 48;
    for (unsigned density : {1u, 2u, 4u}) {
        Canvas full{0,0,640,448,std::vector<std::uint32_t>(640*448*density*density),density};
        full.rgba.back()=0x80ffffff;
        check(valid(full) && ps2::gs::gpu::native_ui_bridge::admit(state,full,target));
        const auto rect=ps2::gs::gpu::native_ui_bridge::write_rect(target,full);
        check(rect.left==0 && rect.top==0 && rect.right==639 && rect.bottom==447);
        full.rgba.pop_back();check(!valid(full));
    }
    Canvas edge{2047, 2047, 1, 1, std::vector<std::uint32_t>(16), 4};
    check(valid(edge)); ++edge.x; check(!valid(edge)); --edge.x; ++edge.y; check(!valid(edge));
    std::cout << "{\"checks\":" << checks << ",\"game_launched\":false}\n";
  } catch (const std::exception &e) { std::cerr << e.what() << '\n'; return 1; }
}
