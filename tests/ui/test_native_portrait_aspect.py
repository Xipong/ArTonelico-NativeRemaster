"""Exercise the render owner's aspect placement and atomic portrait scene commit."""

import os
from pathlib import Path
import re
import subprocess

ROOT = Path(__file__).resolve().parents[2]
RUNTIME = ROOT / 'upstream/runtime/runtime'


def test_portrait_aspect_and_atomic_commit(tmp_path):
    hw = (RUNTIME / 'src/render/gpu/hwdraw.cpp').read_text()
    parts = hw[hw.index('constexpr std::size_t kNoPortraitField'):hw.index('namespace party_coords')]
    functions = '\n'.join(re.search(p, hw, re.M | re.S)[0] for p in (
        r'^bool scene_portrait_commit\(.*?^\}',
        r'^bool scene_portrait_for_dialogue\(.*?^\}',
        r'^void scene_portrait_close\(bool prepare\) \{.*?^\}',
        r'^bool scene_sprite_destination\(.*?^\}',
    ))
    source = r'''
#include "at1_hud_source.hpp"
#include "at1_dialogue_scene.hpp"
#include "at1_window_ui.hpp"
#include "hwdraw.hpp"
#include <bit>
#include <cassert>

using ps2::renderer::gpu::hw::SceneSurfaceBinding;
struct Depth { std::uint64_t resource=31; };
struct Gen {
    std::uint64_t id=17;
    std::uint64_t color_resource=29;
    std::shared_ptr<Depth> depth_owner=std::make_shared<Depth>();
    struct { unsigned color_format=1,depth_format=1; } surface_layout;
    unsigned logical_w=640,logical_h=448;
    struct Paint {
        at1::dialogue_scene::PortraitLink link;
        at1::ui_coordinates::DisplayMetrics display;
    };
    std::array<Paint,2> portrait_paint{};
};
struct {
    bool on=true, valid=true, widescreen=true;
    unsigned width=1601,height=901,logical_w=640,logical_h=448;
    float x_scale=1;
    std::shared_ptr<Gen> gen;
} SC;
struct LOp {
    enum Kind { Draw, Copy, SceneSeal, Absorbed };
    Kind kind;
    Gen *g;
    Gen *src=nullptr;
    std::size_t run_first=0, run_count=0;
    std::uint32_t rect[4]{};
    std::size_t after=0;
    bool destination_snapshot=false, copy_color=false, copy_exact_depth=false;
};
struct V { float x; std::uint32_t si; };
struct Run {
    std::size_t first_vertex, vertices;
    struct { bool gs_source_over=false; } look{};
};
constexpr std::size_t kScenePortraitLimit=at1::hud_source::capacity/2, kHwSetup=60;
struct Scene {
    std::size_t cursor=0;
    std::vector<V> vertices;
    std::vector<Run> runs;
    std::vector<LOp> ops;
    std::vector<std::uint32_t> setups;
} LV;
float f(std::uint32_t x) { return std::bit_cast<float>(x); }
''' + parts + r'''
enum class PortraitDiscard { All };
void scene_portrait_discard(PortraitDiscard) {
    for(auto &g:scene_portraits.groups) g.count=0;
}
bool scene_portrait_retained(const PortraitGroup &) { return false; }
''' + functions + r'''
using F=at1::hud_source::Family;
using at1::camera::project_x;

void exercise(float scale,F side,float expected) {
    SC.gen=std::make_shared<Gen>();
    auto &gen=*SC.gen;
    SC.x_scale=scale;
    const auto dx=portrait_shift(side,SC.logical_w,scale);
    assert(std::abs(dx-expected)<0.00002f);
    const auto phase=portrait_sampling_phase(dx,scale);
    if(scale==.75f)
        assert(phase==(side==F::portrait_left ? std::uint32_t(-159) : 161u));
    else
        assert(std::bit_cast<float>(phase)==dx);
    const float source_x=side==F::portrait_left ? -12.f : 524.f;
    std::uint32_t record[8]{0,0,0,0,
        std::bit_cast<std::uint32_t>(source_x),std::bit_cast<std::uint32_t>(362.f),
        std::bit_cast<std::uint32_t>(128.f),std::bit_cast<std::uint32_t>(86.f)};
    const std::uint32_t scissor[4]{0,0,SC.width,SC.height};
    std::uint32_t original[4]{}, moved[4]{};
    assert(scene_sprite_destination(record,false,scissor,original,0));
    assert(scene_sprite_destination(record,false,scissor,moved,dx));
    assert(moved[1]==original[1] && moved[3]==original[3]);
    if(side==F::portrait_left) assert(moved[0]==0 && original[0]>0);
    else assert(moved[0]+moved[2]==SC.width && original[0]+original[2]<SC.width);
    const auto x0=float(project_x(source_x,640,scale))+dx;
    const auto x1=float(project_x(source_x+128,640,scale))+dx;
    for(unsigned x=0;x<SC.width;++x) {
        const double center=(double(x)+.5)*640/SC.width;
        if(center>x0 && center<x1)
            assert(moved[0]<=x && x<moved[0]+moved[2]);
    }
    const auto display=at1::ui_coordinates::DisplayMetrics{1601,901,1601,901,1};
    at1::window_ui::current_display=display;
    at1::hud_source::enabled=true;
    for(bool complete:{false,true}) for(bool demand:{false,true}) {
        LV={};
        LV.vertices.resize(12);
        LV.runs={{0,6},{6,6}};
        LV.ops={{LOp::Copy,&gen}, {LOp::Draw,&gen,&gen,0,1},
                {LOp::Copy,&gen}, {LOp::Draw,&gen,&gen,1,1}};
        LV.setups.resize(2*kHwSetup);
        scene_portraits.closed=false;
        auto &group=scene_portraits.groups[0];
        group.source={};
        group.source.family=side;
        group.source.display=display;
        group.source.epoch=at1::hud_source::epoch;
        group.source.reserved=4;
        group.source.frame=511;
        group.source.portrait={4,0,1};
        gen.portrait_paint={};
        group.count=complete ? 2 : 1;
        group.target=portrait_target();
        group.recording=scene_portraits.recording;
        group.gen=gen.id;
        for(unsigned p=0;p<2;++p) {
            auto &h=group.pieces[p];
            h={};
            h.vertex=6*p; h.run=p; h.draw=2*p+1;
            h.copy=2*p; h.phase=kHwSetup*p+47;
            h.sampling_phase=phase;
            std::copy_n(moved,4,h.copy_rect.begin());
            std::copy_n(original,4,LV.ops[h.copy].rect);
            LV.setups[h.phase]=1;
            for(unsigned k=0;k<6;++k) {
                LV.vertices[h.vertex+k]={k%2==0 ? x0-dx : x1-dx,p};
                h.x[k]=k%2==0 ? x0 : x1;
            }
        }
        if (demand) {
            const unsigned owner=side==F::portrait_left?1u:2u;
            using at1::dialogue_scene::PortraitLink;
            const PortraitLink intended{4,511,group.source.epoch,owner};
            assert(!scene_portrait_for_dialogue({4,510,intended.epoch,owner},4));
            assert(!scene_portrait_for_dialogue({4,511,intended.epoch+1,owner},4));
            assert(!scene_portrait_for_dialogue({4,511,intended.epoch,3-owner},4));
            assert(!scene_portrait_for_dialogue(intended,3));
            ++gen.id;
            assert(!scene_portrait_for_dialogue(intended,4));
            --gen.id;
            ++gen.color_resource;
            assert(!scene_portrait_for_dialogue(intended,4));
            --gen.color_resource;
            ++gen.depth_owner->resource;
            assert(!scene_portrait_for_dialogue(intended,4));
            --gen.depth_owner->resource;
            ++gen.logical_w;
            assert(!scene_portrait_for_dialogue(intended,4));
            --gen.logical_w;
            // Native composition owns its destination Copy without a source binding.
            for(unsigned i=0;i<2;++i) {
                LV.ops[2*i].copy_color=true;
                LV.ops[2*i+1].src=nullptr;
                LV.ops[2*i+1].destination_snapshot=true;
            }
            ++LV.ops[3].after;
            assert(!scene_portrait_for_dialogue(intended,4));
            --LV.ops[3].after;
            assert(scene_portrait_for_dialogue(intended,4)==complete);
            assert(scene_portrait_for_dialogue(intended,4)==complete);
            ++at1::window_ui::current_display.revision;
            assert(!scene_portrait_for_dialogue(intended,4));
            at1::window_ui::current_display=display;
        }
        scene_portrait_close(true);
        for(unsigned p=0;p<2;++p) {
            assert(LV.setups[kHwSetup*p+47]==(complete ? phase : 1u));
            assert(LV.vertices[6*p].x==(complete ? x0 : x0-dx));
            const auto *rect=complete ? moved : original;
            assert(std::equal(rect,rect+4,LV.ops[2*p].rect));
        }
    }
}
int main() {
    using at1::camera::x_scale;
    static_assert(portrait_shift(F::party,640,.75f)==0);
    static_assert(portrait_shift(F::portrait_left,640,1.0f)==0);
    for(auto [scale,inset] : {std::pair{x_scale({16,9}),80.f},
                             std::pair{x_scale({16,10}),160.f/3},
                             std::pair{x_scale({21,9}),960.f/7}}) {
        exercise(scale,F::portrait_left,-inset);
        exercise(scale,F::portrait_right,inset);
    }
}
'''
    cpp, exe = tmp_path / 'portrait.cpp', tmp_path / 'portrait'
    cpp.write_text(source)
    subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++20', '-O1', '-Wall', '-Wextra', '-Werror',
                    '-I' + str(ROOT / 'native'), '-I' + str(RUNTIME / 'include'),
                    '-I' + str(RUNTIME / 'src/render/gpu'),
                    '-I' + str(ROOT / 'upstream/runtime/engine/include'),
                    '-I' + str(ROOT / 'native/hal/include'),
                    str(cpp), '-o', str(exe)], check=True, timeout=60)
    subprocess.run([str(exe)], check=True, timeout=15)
