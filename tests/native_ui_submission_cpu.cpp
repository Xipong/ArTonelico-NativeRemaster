// Exact production draw_native_ui / Arena / append / parameter / dispatch slice.
// Hardware/cache notifications and flush are recording boundaries, NOT a GPU.
#include "gs/gpu/gpu.hpp"
#include "gs/gpu/at1_native_ui_bridge.hpp"
#include "gs/gpu/hwdraw.hpp"
#include "at1_hud_packets.hpp"
#include "native_ui_samples.hpp"
#include <array>
#include <cstring>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
namespace ps2::gs::gpu {
#include "native_ui_submit_types.inc"
Mode g_mode = Mode::primary;
bool g_device = true, g_pc_scene = false, g_dec_on = true;
std::array<bool, kPipelines> g_pipelines;
unsigned g_scale = 1;
std::vector<std::string> events;
struct Written { unsigned bp, bw, psm; int x0, y0, x1, y1; std::uint64_t lo, hi; };
Written bounds{};
void flush_all() { events.push_back("flush"); }
Written pages(unsigned bp, unsigned bw, unsigned psm, int x0, int y0, int x1, int y1) {
    return bounds = {bp, bw, psm, x0, y0, x1, y1, 16, 32};
}
void hd_written(Written, unsigned) { events.push_back("hd"); }
void mark_rendered(Written) { events.push_back("rendered"); }
void stamp_pages(Written, bool) { events.push_back("decode"); }
bool draw_hud_caption(const State &, const at1::native_ui::Canvas &, const char **) {
    // This fixture exercises canonical canvases without authenticated HUD
    // ownership; that separate consumer must never be entered here.
    throw std::runtime_error("unexpected authenticated HUD caption boundary");
}

namespace hw {
SceneCanvas next_scene{};
void scene_position(unsigned pos) {
    if (pos != g_commands.size()) throw std::runtime_error("scene command ordering");
    events.push_back("scene-pos");
}
SceneCanvas scene_canvas(const native_ui_bridge::Target &, const at1::native_ui::Canvas &,
                         std::uint32_t offset, std::uint64_t lo, std::uint64_t hi) {
    if (offset != g_param_records.size() * kParamStride || lo != 16 || hi != 32)
        throw std::runtime_error("scene parameter ownership");
    events.push_back("scene-canvas");
    return next_scene;
}
void scene_writer(std::uint64_t, std::uint64_t, std::uint32_t, const std::uint32_t *, SceneUploadParams) {
    events.push_back("scene-writer");
}
}
#include "native_ui_submit_functions.inc"
}
int main() {
    using namespace ps2::gs;
    using namespace ps2::gs::gpu;
    unsigned checks = 0;
    const auto check = [&](bool ok) { ++checks; if (!ok) throw std::runtime_error("native submission " + std::to_string(checks)); };
    try {
        g_pipelines.fill(true);
        State state{}; state.prmodecont = 1;
        state.ctx[0].frame = 2ull << 16;
        state.ctx[0].xyoffset = (1728 * 16ull) | ((1824 * 16ull) << 32);
        state.ctx[0].scissor = 127ull << 16 | 63ull << 48;
        g_pc_scene = true;
        hw::next_scene = {5, 6, 7, 8, 640, 448, true};
        auto scene_input = native_ui_samples::grid(1, 3);
        check(draw_native_ui(state, scene_input));
        const auto &scene_params = g_param_records.back();
        check(scene_params[2] == 62 && scene_params[4] == 3 && scene_params[13] == 0 &&
              scene_params[17] == 640 && scene_params[18] == 448 && scene_params[19] == 5 &&
              scene_params[20] == 6 && scene_params[21] == 7 && scene_params[22] == 8 && scene_params[23] == 1);
        check(events == std::vector<std::string>({"flush", "scene-pos", "scene-canvas", "hd", "rendered", "decode"}));
        events.clear();
        hw::next_scene = {};
        check(draw_native_ui(state, scene_input));
        check(g_param_records.back()[23] == 0);
        check(events == std::vector<std::string>({"flush", "scene-pos", "scene-canvas", "scene-writer", "hd", "rendered", "decode"}));
        g_pc_scene = false;
        g_arena.clear(); g_commands.clear(); g_param_records.clear();
        for (unsigned scale : {1u, 2u, 3u, 4u, 5u, 6u}) for (unsigned density : {1u, 2u, 4u}) {
            g_scale = scale;
            auto c = native_ui_samples::grid(density, 0);
            const auto old_words = g_arena.size(), old_commands = g_commands.size();
            events.clear();
            check(draw_native_ui(state, c));
            check(events == std::vector<std::string>({"flush", "hd", "rendered", "decode"}));
            check(g_commands.size() == old_commands + 1 && g_param_records.size() == g_commands.size());
            const auto &p = g_param_records.back();
            check(p[2] == 62 && p[3] == 30 && p[4] == 3 && p[5] == 3 && p[6] == old_words && p[12] == density);
            check(g_arena.size() == old_words + c.rgba.size() + 1);
            check(std::equal(c.rgba.begin(), c.rgba.end(), g_arena.data() + p[6]));
            const auto command = g_commands.back();
            check(command.pipeline == kNativeUi && command.x == (9 * scale * scale + 63) / 64 && command.y == 1);
            check(bounds.x0 == 62 && bounds.y0 == 30 && bounds.x1 == 64 && bounds.y1 == 32);
            const auto owned = c.rgba;
            c.rgba.assign(c.rgba.size(), 0xdeadbeef);
            check(std::equal(owned.begin(), owned.end(), g_arena.data() + p[6]));
        }
        auto c = native_ui_samples::grid(4, 3);
        for (unsigned kind = 0; kind < 6; ++kind) {
            const auto words = g_arena.size(), commands = g_commands.size(), params = g_param_records.size();
            events.clear(); auto bad = c;
            if (kind == 0) g_mode = Mode::off;
            if (kind == 1) g_device = false;
            if (kind == 2) g_pipelines[kNativeUi] = false;
            if (kind == 3) bad.raster_scale = 3;
            if (kind == 4) bad.rgba.back() = 0x81000000;
            if (kind == 5) bad.rgba.pop_back();
            const char *reason=nullptr;
            check(!draw_native_ui(state, bad,&reason));
            const char *expected[]={"non-primary-renderer","native-ui-pipeline-unavailable","native-ui-pipeline-unavailable","invalid-canvas","opacity-domain","invalid-canvas"};
            check(reason && !std::strcmp(reason,expected[kind]));
            check(events.empty() && g_arena.size() == words && g_commands.size() == commands && g_param_records.size() == params);
            g_mode = Mode::primary; g_device = true; g_pipelines[kNativeUi] = true;
        }
        // Force the real Arena growth path at the admitted maximum, preserving
        // previously published payloads. Never store caller pointers in queue.
        std::vector<unsigned> previous(g_arena.data(), g_arena.data() + g_arena.size());
        c = {0, 0, 432, 268, std::vector<std::uint32_t>(432 * 268 * 16, 0x80ffffff), 4};
        state.ctx[0].frame = 10ull << 16; state.ctx[0].scissor = 639ull << 16 | 319ull << 48;
        check(draw_native_ui(state, c));
        check(std::equal(previous.begin(), previous.end(), g_arena.data()));
        check(g_arena.size() == previous.size() + c.rgba.size() + 1);
        c = {}; // producer lifetime ends before hardware submission
        check(g_arena[g_arena.size() - 2] == 0x80ffffff && g_arena[g_arena.size() - 1] == 0);
        // The old queue's clear/reuse boundary has no density-specific state.
        g_arena.clear(); g_commands.clear(); g_param_records.clear();
        c = native_ui_samples::grid(1, 3); g_scale = 1;
        check(draw_native_ui(state, c)); check(g_param_records[0][6] == 0 && g_param_records[0][12] == 1);
        // Sparse pages own complete source blocks and dispatch just their live
        // logical pixels. Mutating the producer cannot alter queued records.
        for (unsigned density : {1u, 2u, 4u}) for (unsigned scale = 1; scale <= 6; ++scale) {
            g_scale = scale;
            c = {62, 30, 3, 3, std::vector<std::uint32_t>(9 * density * density, 0x00123456), density};
            c.rgba[density * density * 3 + density] = 0x8044aabb; // logical pixel (1,1)
            c.rgba.back() = 0x0177bb11; // low-alpha coverage on the last logical pixel
            const auto words = g_arena.size(), commands = g_commands.size();
            events.clear(); check(draw_native_ui(state, c));
            check(events == std::vector<std::string>({"flush", "hd", "rendered", "decode"}));
            const auto &p = g_param_records.back();
            const auto record = 1 + density * density;
            check(p[13] == 1 && p[14] == 2 && p[12] == density && p[6] == words);
            check(g_arena.size() == words + 2 * record + 1);
            check(g_arena[p[6]] == 4 && g_arena[p[6] + record] == 8);
            check(g_commands.size() == commands + 1 && g_commands.back().x == (2 * scale * scale + 63) / 64);
            for (unsigned n = 0; n < 2; ++n) for (unsigned y = 0; y < density; ++y)
            for (unsigned x = 0; x < density; ++x) {
                const auto pixel = n ? 8 : 4;
                const auto source = ((pixel / 3) * density + y) * 3 * density + (pixel % 3) * density + x;
                check(g_arena[p[6] + n * record + 1 + y * density + x] == c.rgba[source]);
            }
            std::vector<unsigned> owned(g_arena.data() + words, g_arena.data() + g_arena.size());
            std::fill(c.rgba.begin(), c.rgba.end(), 0xdeadbeef);
            check(std::equal(owned.begin(), owned.end(), g_arena.data() + words));
        }
        // A transparent native page is accepted without invalidating caches
        // or flushing unrelated preceding draws.
        c = {62, 30, 3, 3, std::vector<std::uint32_t>(9, 0x00ffffff)};
        const auto words = g_arena.size(), commands = g_commands.size(), params = g_param_records.size();
        events.clear(); check(draw_native_ui(state, c));
        check(events.empty() && words == g_arena.size() && commands == g_commands.size() && params == g_param_records.size());
        // Native atlas commands always own their immutable glyph payload.
        c = native_ui_samples::glyph_grid(2,3);
        const auto glyph_old = g_arena.size();
        events.clear();
        std::vector<unsigned> packed; check(at1::native_ui::make_glyph_stream(c,packed));
        check(draw_native_ui(state,c));
        check(g_param_records.back()[13]==2 && g_param_records.back()[14]==29*28);
        check(std::equal(packed.begin(),packed.end(),g_arena.data()+glyph_old));
        c.glyphs.clear(); check(std::equal(packed.begin(),packed.end(),g_arena.data()+glyph_old));
        c.glyph_opacity=0; events.clear(); check(draw_native_ui(state,c)); check(events.empty());
        c = native_ui_samples::glyph_grid(2,3); c.x=3; c.wide_pc=true;
        events.clear(); check(draw_native_ui(state,c));
        // A stale compatibility flag must not squash the canonical write or
        // select a retired widescreen shader mode.
        const auto &canonical=g_param_records.back();
        check(canonical[2]==3 && canonical[4]==29 && canonical[13]==2 && canonical[15]==29 && canonical[16]==3);
        c=native_ui_samples::glyph_grid(4,3);
        for(auto &q:c.glyphs){auto tile=std::make_shared<at1::native_ui::HighGlyph>();tile->fill(0xff);q.glyph.high=tile;}
        events.clear(); check(draw_native_ui(state,c));check(g_param_records.back()[13]==4);
        c.x=3;c.wide_pc=true;check(draw_native_ui(state,c));check(g_param_records.back()[13]==4);
        for(unsigned i=0;i<c.glyphs.size();++i){c.glyphs[i].x=int(i%2)*14;c.glyphs[i].y=int(i/2)*14;c.glyphs[i].fraction24=12;}
        check(at1::native_ui::direct_high_coverage(c));
        check(draw_native_ui(state,c));check(g_param_records.back()[13]==6);
        c.wide_pc=false;check(draw_native_ui(state,c));check(g_param_records.back()[13]==6);
        c.glyphs.back().glyph.high.reset();events.clear();check(!draw_native_ui(state,c));check(events.empty());
        c = native_ui_samples::glyph_grid(2,3); c.glyphs[0].x=-1;
        events.clear(); check(!draw_native_ui(state,c)); check(events.empty());
        std::cout << "{\"checks\":" << checks << ",\"gpu_executed\":false}\n";
    } catch (const std::exception &e) { std::cerr << e.what() << '\n'; return 1; }
}
