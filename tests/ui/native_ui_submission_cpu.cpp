// Exact production draw_native_ui / Arena / append / parameter / dispatch slice.
// Hardware/cache notifications and flush are recording boundaries, NOT a GPU.
#include "gs/gpu/gpu.hpp"
#include "at1_native_ui_bridge.hpp"
#include "gs/gpu/hwdraw.hpp"
#if __has_include("gs/gpu/native_bank_clear.hpp")
#include "gs/gpu/native_bank_clear.hpp"
#endif
#include "at1_hud_packets.hpp"
#include "gs/gpu/at1_hd_textures.hpp"
#include "../native_ui_samples.hpp"
#include <array>
#include <cstring>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_map>
namespace ps2::gs::gpu {
struct DenseEffectTarget; // outside the extracted slice; Command only carries an empty shared_ptr here
#include "native_ui_submit_types.inc"
Mode g_mode = Mode::primary;
bool g_device = true, g_pc_scene = true;
unsigned g_scale = 1;
std::vector<std::string> events;
struct Range { std::uint64_t lo,hi; bool operator==(const Range &) const = default; };
std::vector<Range> rendered;
std::vector<Range> materialized;
void flush_all() { events.push_back("flush"); materialized.clear(); }
void materialize_images(Range r,bool revoke) {
    if (!revoke) throw std::runtime_error("canvas must retire aliased image placements");
    materialized.push_back(r); events.push_back("images");
}
void hd_written(Range, unsigned) { events.push_back("hd"); }
void mark_rendered(Range r) {
    if (std::find(materialized.begin(),materialized.end(),r)==materialized.end())
        throw std::runtime_error("canvas wrote an unprepared image range");
    events.push_back("rendered"); rendered.push_back(r);
}
void stamp_pages(Range) { events.push_back("decode"); }
bool draw_hud_caption(const State &, const at1::native_ui::Canvas &, const char **) {
    // This fixture exercises canonical canvases without authenticated HUD
    // ownership; that separate consumer must never be entered here.
    throw std::runtime_error("unexpected authenticated HUD caption boundary");
}

namespace hw {
SceneCanvas next_scene{0,0,0,0,640,448,false,0,0};
void scene_position(unsigned pos) {
    if (pos != g_commands.size()) throw std::runtime_error("scene command ordering");
    events.push_back("scene-pos");
}
SceneCanvas scene_canvas(const native_ui_bridge::Target &, const at1::native_ui::Canvas &,
                         std::uint32_t offset) {
    if (offset != g_param_records.size() * kParamStride)
        throw std::runtime_error("scene parameter ownership");
    events.push_back("scene-canvas");
    return next_scene;
}
}
bool resident_ink_stream(const at1::native_ui::Canvas &c,std::vector<std::uint32_t> &words) {
    unsigned next=0;
    return at1::native_ui::make_ink_stream(c,[&](const auto &,unsigned &offset) {
        offset=next;next+=1152;return true;
    },words);
}
#include "native_ui_submit_functions.inc"
}
int main() {
    using namespace ps2::gs;
    using namespace ps2::gs::gpu;
    unsigned checks = 0;
    const auto check = [&](bool ok) { ++checks; if (!ok) throw std::runtime_error("native submission " + std::to_string(checks)); };
    try {
        State state{}; state.prmodecont = 1;
        state.ctx[0].frame = 2ull << 16;
        state.ctx[0].xyoffset = (1728 * 16ull) | ((1824 * 16ull) << 32);
        state.ctx[0].scissor = 127ull << 16 | 63ull << 48;
        g_pc_scene = true;
        // The original caller may retire a clipped canvas, without opening
        // a renderer command or dirtying a physical page in the other bank.
        auto outside=state;
        outside.ctx[0].frame=0x10a0000;
        outside.ctx[0].scissor=639ull<<16 | 447ull<<48;
        auto sparse=native_ui_samples::grid(1,3);
        std::fill(sparse.rgba.begin(),sparse.rgba.end(),0u); sparse.rgba.back()=0x80ffffff;
        for (auto clipped : {native_ui_samples::grid(1,3),sparse,native_ui_samples::glyph_grid(2,3)}) {
            clipped.x=520; clipped.y=448;
            const auto before=g_arena.size();
            check(draw_native_ui(outside,clipped));
            check(events.empty() && rendered.empty() && g_commands.empty() && g_param_records.empty() && g_arena.size()==before);
        }
        auto partial=native_ui_samples::grid(1,3);
        partial.x=574; partial.y=446;
        auto clip=outside; clip.ctx[0].scissor=575ull<<16 | 447ull<<48;
        check(draw_native_ui(clip,partial));
        check(rendered==std::vector<Range>{{0x114000,0x116000}});
        check(g_param_records.back()[2]==574 && g_param_records.back()[3]==446 && g_param_records.back()[4]==3 && g_param_records.back()[5]==3);
        check(std::equal(partial.rgba.begin(),partial.rgba.end(),g_arena.data()+g_param_records.back()[6]));
        // A narrow write crossing two row boundaries must not publish the
        // untouched intervening horizontal pages to the writer trackers.
        partial.x=62; partial.y=30;
        clip.ctx[0].scissor=63ull<<16 | 447ull<<48;
        rendered.clear();
        check(draw_native_ui(clip,partial));
        check(rendered==std::vector<Range>{{0,0x2000},{0x14000,0x16000}});
        events.clear(); rendered.clear(); g_arena.clear(); g_commands.clear(); g_param_records.clear();
        hw::next_scene = {5, 6, 7, 8, 640, 448, true,62,30,0.75f};
        auto scene_input = native_ui_samples::grid(1, 3);
        check(draw_native_ui(state, scene_input));
        const auto &scene_params = g_param_records.back();
        check(scene_params[2] == 62 && scene_params[4] == 3 && scene_params[13] == 0 &&
              scene_params[17] == 640 && scene_params[18] == 448 && scene_params[19] == 5 &&
              scene_params[20] == 6 && scene_params[21] == 7 && scene_params[22] == 8 && scene_params[23] == 1 &&
              scene_params[24] == 0 && scene_params[25] == 62 && scene_params[26] == 30 && scene_params[27] == 1);
        check(events == std::vector<std::string>({"flush", "images", "images", "scene-pos", "scene-canvas", "hd", "rendered", "decode", "hd", "rendered", "decode"}));
        // Independent source origin only enters the PC scene parameters.
        // Canonical dispatch and copied pixels retain the original coordinates.
        scene_input.wide_origin=std::array{100,42};
        hw::next_scene.source_x=100;hw::next_scene.source_y=42;
        check(draw_native_ui(state,scene_input));
        check(g_param_records.back()[2]==62 && g_param_records.back()[3]==30 &&
              g_param_records.back()[25]==100 && g_param_records.back()[26]==42 && g_param_records.back()[27]==1);
        check(std::equal(scene_input.rgba.begin(),scene_input.rgba.end(),g_arena.data()+g_param_records.back()[6]));
        scene_input.wide_origin.reset();
        events.clear();
        hw::next_scene = {};
        const auto queued = g_commands.size(), parameters = g_param_records.size(), words_before_refusal = g_arena.size();
        const char *unavailable = nullptr;
        check(!draw_native_ui(state, scene_input, &unavailable));
        check(unavailable && !std::strcmp(unavailable, "native-canvas-target-unavailable"));
        check(g_commands.size() == queued && g_param_records.size() == parameters &&
              g_arena.size() == words_before_refusal &&
              events == std::vector<std::string>({"flush", "images", "images", "scene-pos", "scene-canvas"}));
        // Empty projected bounds do not revoke the canonical source write.
        hw::next_scene = {0,0,0,0,128,64,false,0,0};
        events.clear();
        check(draw_native_ui(state, scene_input));
        check(g_param_records.back()[23] == 0 && g_param_records.back()[24] == 0 &&
              g_param_records.back()[25] == 0 && g_param_records.back()[26] == 0 && g_param_records.back()[27] == 1);
        const std::vector<std::string> written_events{"flush", "images", "images", "scene-pos", "scene-canvas", "hd", "rendered", "decode", "hd", "rendered", "decode"};
        check(events == written_events);
        // A sparse producer with a nonempty projection still publishes the
        // complete dense grid, including the last (lowest-alpha) texel.
        auto projected = at1::native_ui::Canvas{62, 30, 3, 3, std::vector<std::uint32_t>(9 * 16, 0x00123456), 4};
        projected.rgba.back() = 0x0177bb11;
        hw::next_scene = {5, 6, 7, 8, 640, 448, true,62,30,0.75f};
        events.clear();
        check(draw_native_ui(state, projected));
        check(events == written_events);
        const auto &dense = g_param_records.back();
        check(dense[13] == 0 && dense[14] == 9 && dense[21] == 7 && dense[22] == 8);
        check(std::equal(projected.rgba.begin(), projected.rgba.end(), g_arena.data() + dense[6]));
        hw::next_scene = {0,0,0,0,128,64,false,0,0};
        g_arena.clear(); g_commands.clear(); g_param_records.clear();
        for (unsigned scale : {1u, 2u, 3u, 4u, 5u, 6u}) for (unsigned density : {1u, 2u, 4u}) {
            g_scale = scale;
            auto c = native_ui_samples::grid(density, 0);
            const auto old_words = g_arena.size(), old_commands = g_commands.size();
            events.clear();
            check(draw_native_ui(state, c));
            check(events == written_events);
            check(g_commands.size() == old_commands + 1 && g_param_records.size() == g_commands.size());
            const auto &p = g_param_records.back();
            check(p[2] == 62 && p[3] == 30 && p[4] == 3 && p[5] == 3 && p[6] == old_words && p[12] == density);
            check(g_arena.size() == old_words + c.rgba.size() + 1);
            check(std::equal(c.rgba.begin(), c.rgba.end(), g_arena.data() + p[6]));
            const auto command = g_commands.back();
            check(command.pipeline == kNativeUi && command.x == (9 * scale * scale + 63) / 64 && command.y == 1);
            check(rendered[rendered.size()-2] == Range{0,0x4000} && rendered.back() == Range{0x4000,0x8000});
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
            if (kind == 2) g_pc_scene = false;
            if (kind == 3) bad.raster_scale = 3;
            if (kind == 4) bad.rgba.back() = 0x81000000;
            if (kind == 5) bad.rgba.pop_back();
            const char *reason=nullptr;
            check(!draw_native_ui(state, bad,&reason));
            const char *expected[]={"non-primary-renderer","native-ui-pipeline-unavailable","native-ui-pipeline-unavailable","invalid-canvas","opacity-domain","invalid-canvas"};
            check(reason && !std::strcmp(reason,expected[kind]));
            check(events.empty() && g_arena.size() == words && g_commands.size() == commands && g_param_records.size() == params);
            g_mode = Mode::primary; g_device = true; g_pc_scene = true;
        }
        // Force the real Arena growth path at the admitted maximum, preserving
        // previously published payloads. Never store caller pointers in queue.
        std::vector<unsigned> previous(g_arena.data(), g_arena.data() + g_arena.size());
        c = {0, 0, 640, 448, std::vector<std::uint32_t>(640 * 448 * 16, 0x80ffffff), 4};
        state.ctx[0].frame = 10ull << 16; state.ctx[0].scissor = 639ull << 16 | 447ull << 48;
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
            check(events == written_events);
            const auto &p = g_param_records.back();
            const auto record = 1 + density * density;
            check(p[13] == 1 && p[14] == 2 && p[12] == density && p[6] == words);
            check(g_arena.size() == words + 2 * record + 1);
            check(g_arena[p[6]] == 4 && g_arena[p[6] + record] == 8 && g_arena[p[6] + 2 * record] == 0);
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
        c = {62, 30, 3, 3, std::vector<std::uint32_t>(9 * 16, 0x00ffffff), 4};
        const auto words = g_arena.size(), commands = g_commands.size(), params = g_param_records.size();
        for (auto scene : {hw::SceneCanvas{}, hw::next_scene, hw::SceneCanvas{5,6,7,8,640,448}}) {
            hw::next_scene = scene;
            for (unsigned psm : {PSMCT24, PSMCT32}) {
                auto transparent = state; transparent.ctx[0].frame |= std::uint64_t(psm) << 24;
                events.clear(); check(draw_native_ui(transparent, c));
                check(events.empty() && words == g_arena.size() && commands == g_commands.size() && params == g_param_records.size());
            }
        }
        hw::next_scene = {0,0,0,0,128,64,false,0,0};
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
        c = native_ui_samples::glyph_grid(2,3); c.x=3;
        events.clear(); check(draw_native_ui(state,c));
        // The GS write uses the authored span, not its later presentation affine.
        const auto &canonical=g_param_records.back();
        check(canonical[2]==3 && canonical[4]==29 && canonical[13]==2 && canonical[15]==29 && canonical[16]==3);
        c=native_ui_samples::glyph_grid(4,3);
        for(auto &q:c.glyphs){auto tile=std::make_shared<at1::native_ui::HighGlyph>();tile->fill(0xff);q.glyph.high=tile;}
        events.clear(); check(draw_native_ui(state,c));check(g_param_records.back()[13]==4);
        c.x=3;check(draw_native_ui(state,c));check(g_param_records.back()[13]==4);
        for(unsigned i=0;i<c.glyphs.size();++i){c.glyphs[i].x=int(i%2)*14;c.glyphs[i].y=int(i/2)*14;c.glyphs[i].fraction24=12;}
        check(at1::native_ui::direct_high_coverage(c));
        check(draw_native_ui(state,c));check(g_param_records.back()[13]==6);
        c.glyphs.back().glyph.high.reset();events.clear();check(!draw_native_ui(state,c));check(events.empty());
        c = native_ui_samples::glyph_grid(2,3); c.glyphs[0].x=-1;
        events.clear(); check(!draw_native_ui(state,c)); check(events.empty());
        // Two placed glyphs share one resident tile; only instance metadata
        // crosses the command arena, including after the producer dies.
        {
            using namespace at1::native_ui;
            auto tile=std::make_shared<HighGlyph>();tile->fill(0xff);
            auto ink=std::make_shared<InkGeometry>();
            ink->mode=OutlineMode::area;
            ink->glyphs.push_back({tile,0,0,128,128,0,0,96,96,0x80665544});
            ink->glyphs.push_back({tile,16*1536,0,128,128,0,0,96,96,0x40776655});
            Canvas text{};text.x=2;text.y=3;text.width=32;text.height=16;
            text.raster_scale=4;text.ink=ink;
            check(valid(text) && text.rgba.empty());
            unsigned uploads=0;
            std::vector<std::uint32_t> instances;
            check(make_ink_stream(text,[&](const auto &t,unsigned &offset){
                check(t==tile);++uploads;offset=0;return true;
            },instances));
            check(uploads==1 && instances.size()<64);
            check(instances[0]==2 && instances[2]==unsigned(OutlineMode::area));
            const auto payload=g_arena.size();
            const auto prior_commands=g_commands.size();
            check(draw_native_ui(state,text));
            check(g_commands.size()==prior_commands+1 && g_param_records.back()[13]==9);
            check(g_param_records.back()[6]==payload && g_arena.size()==payload+instances.size()+1);
            text={};ink.reset();tile.reset();
            check(std::equal(instances.begin(),instances.end(),g_arena.data()+payload));
        }
        std::cout << "{\"checks\":" << checks << ",\"gpu_executed\":false}\n";
    } catch (const std::exception &e) { std::cerr << e.what() << '\n'; return 1; }
}
