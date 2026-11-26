"""The render-side model witness may accompany only its actual canonical seal."""
import os
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'upstream' / 'runtime'
RT = RUNTIME / 'runtime'


def test_model_picture_evidence(tmp_path):
    source = tmp_path / 'evidence.cpp'
    target = tmp_path / 'evidence'
    cpp = r'''
#include "model_picture_evidence.hpp"
#include <cassert>
#include <cstring>

namespace hw=ps2::gs::gpu::hw;
namespace author=at1::effect_author;
using ps2::at1_native_model_ingress::PoseWitness;
using at1::scene_transport::Stamp;

namespace queue { enum Kind { kVblank, kPresent }; }
struct DisplayRegs { int unused{}; };
namespace tail_trace {
std::uint64_t source_frame=0;
struct Scope { Scope(const char*,std::uint64_t,std::uint64_t) {} };
}
namespace ps2::gs::authored_scene {
namespace transport=at1::scene_transport;
std::uint64_t layout=9;
Stamp source_stamp(std::uint64_t frame) { return {frame,layout}; }
}
namespace authored_scene=ps2::gs::authored_scene;
namespace ps2::gs::gpu::hw {
ModelShadowMotion spy;
bool model_motion_enabled() {return true;}
void reset_model_motion() noexcept {spy.reset();}
void seal_model_motion(Stamp stamp,std::uint64_t picture) noexcept {spy.seal(stamp,picture);}
void seal_model_motion(Stamp stamp) noexcept {spy.seal(stamp,1);} // also permits the red baseline
void finish_model_picture() noexcept {spy.finish_picture();}
}
namespace ps2::gs::gpu {
bool title_pending=false;
void reset_title() {}
void flush() {}
}
namespace gpu=ps2::gs::gpu;
namespace at1::model_transport {
struct { bool active(){return false;} void poison(){} void present(unsigned){} } receiver;
}
namespace rb { void render_boundary(unsigned){} }
namespace trace {
std::uint64_t g_frame=47;
void frame_start(std::uint64_t frame){g_frame=frame;}
}
bool gpu_on(){return true;}
std::atomic<unsigned> g_presented{0};
unsigned g_present_frame{};
[[maybe_unused]] int g_present_aspect{};
bool g_present_movie{};
bool saw_model{};
void dispatch(queue::Kind kind,unsigned frame,unsigned flags,bool bank_current) {
    const struct Header {queue::Kind type; unsigned arg0,arg1;} h{kind,frame,flags};
    DisplayRegs original;
    const auto *payload=&original;
    bool presented=false;
    const auto on_present=[&](const DisplayRegs &) {
        saw_model=hw::spy.take(g_present_frame,authored_scene::layout,bank_current?100u:0u).has_value();
    };
    switch (h.type) {
        RUNTIME_DISPATCH
    }
    assert(presented==(kind==queue::kPresent));
}

int main() {
    hw::ModelShadowMotion motion;
    const Stamp interval{47,9};
    const PoseWitness witness{17,3,9,{}};
    author::Material material;
    material.depth_write=true;
    auto mesh=std::make_shared<const author::MeshGeometry>(
        author::MeshGeometry{{{}, {}, {}}, {0,1,2}});
    const auto rgba=std::make_shared<const author::RgbaImage>(
        author::RgbaImage{1,1,{{0,0,0,255}}});
    const author::Group group{{{{0,0,640,448}}},{{1,rgba,17,false}},
        {author::MeshDraw{0,1,mesh,0,3,material,{}}}};
    auto malformed=group;
    std::get<author::MeshDraw>(malformed.passes.front()).geometry.reset();
    assert(!motion.stage(interval,witness,100,malformed));
    assert(!motion.stage(interval,witness,100,group)); // refusal poisons this interval
    motion.reset();
    assert(motion.stage(interval,witness,100,group));
    motion.seal(interval,48);
    assert(!motion.take(47,9,100)); // interval ID isn't the picture ID
    assert(!motion.take(48,8,100)); // layout changed between staging and selection
    assert(!motion.take(48,9,0)); // no exact current color/depth bank
    auto evidence=motion.take(48,9,100);
    assert(evidence && evidence->picture==48 && evidence->bank==100);
    assert(evidence->interval.stamp==interval && evidence->interval.witness==witness);
    assert(evidence->interval.draw.geometry==mesh && evidence->interval.time_ns==100);
    assert(!motion.take(48,9,100)); // one shot
    assert(!motion.stage(interval,witness,100,group)); // marker after seal
    motion.reset();

    assert(motion.stage(interval,witness,100,group));
    motion.seal({47,8},48);
    assert(!motion.take(48,9,100));
    motion.reset();
    assert(motion.stage(interval,witness,100,group));
    motion.seal(interval,48);
    motion.finish_picture(); // consumer declined/missing surface; not reusable
    assert(!motion.take(48,9,100));
    motion.reset(); // VBlank or load
    assert(motion.stage({48,9},witness,200,group));
    motion.seal({48,9},49);
    motion.reject();
    assert(!motion.take(49,9,101)); // malformed delivery cannot leave a trusted witness
    motion.reset();
    assert(motion.stage({48,9},witness,200,group));
    motion.seal({48,9},49);
    assert(motion.take(49,9,101));

    // The actual bus order is Present then VBlank. Evidence must be
    // available inside on_present and unavailable if selection isn't current.
    assert(hw::spy.stage(interval,witness,100,group));
    dispatch(queue::kPresent,48,0,true);
    assert(saw_model);
    dispatch(queue::kVblank,48,0,true);
    assert(hw::spy.stage({48,9},witness,200,group));
    dispatch(queue::kPresent,49,0,false);
    assert(!saw_model && !hw::spy.take(49,9,100));
    dispatch(queue::kVblank,49,0,true);
    assert(hw::spy.stage({49,9},witness,300,group));
    dispatch(queue::kPresent,50,4,true);
    assert(!saw_model); // FMV can't borrow model evidence
}
'''
    gs = (RT / 'src' / 'gs' / 'gs.cpp').read_text()
    dispatch = gs[gs.index('        case queue::kVblank:'):gs.index('        case queue::kState:')]
    source.write_text(cpp.replace('RUNTIME_DISPATCH', dispatch))
    subprocess.run([os.environ.get('CXX', 'g++'), '-std=c++20', '-O2', '-Wall', '-Wextra',
                    '-Werror', '-DPS2_GPU', '-DAT1_NATIVE_MODEL_SHADOW', '-I', RT / 'include', '-I', RT / 'src' / 'gs' / 'gpu',
                    '-I', RUNTIME / 'engine' / 'include', source, '-o', target],
                   check=True, timeout=30)
    subprocess.run([target], check=True, timeout=10)
