"""Execute the production opt-in consumer with an observed private runner.

This proves ownership, admission and frame ordering, not GPU pixels or presentation safety.
"""
from pathlib import Path
import os
import subprocess
ROOT = Path(__file__).resolve().parents[1]


def test_runtime_scene_motion(tmp_path):
    gpu = (ROOT/'upstream/runtime/runtime/src/gs/gpu/gpu.cpp').read_text()
    start = gpu.index('bool verify_owned_motion_prefix(')
    consumer = gpu[start:gpu.index('\nvoid verify_isolated_replay_impl()', start)]
    unit = (ROOT/'tests/sprite_translation_cpu.cpp').read_text()
    unit = unit.replace('params,arena;};', 'params,arena;std::vector<ps2::at1_scene_provenance::GpuReceipt> scene;};')
    support = r'''
#include <memory>
#include <span>
#include <stdexcept>
namespace at1_scene_capture=ps2::at1_scene_capture;
namespace isolated_replay=ps2::gs::isolated_replay;
using BenchSubmit=Submission;
struct {std::vector<Submission> subs;} g_bench;
std::size_t g_replay_first_frame_end=0;
unsigned g_scale=1,g_tile=16,kRaster=2;
unsigned pipeline_of(const Command &c){return c.pipeline;}
bool fence_ok=true,reset_on_fence=false;
bool wait_gpu(){
 if(reset_on_fence)++ps2::at1_scene_provenance::minimum_serial;
 return fence_ok;
}
struct Probe {
 unsigned calls=0;bool fail=false,throw_now=false;
 template<class Subs,class Lookup> bool run(const Subs &subs,Lookup lookup,
                                             std::span<const unsigned> patch,std::size_t offset,
                                             std::size_t target){
  ++calls;assert(subs.size()==2&&target==0);
  assert(subs[1].scene_submission==8); // include foreground, exclude later pose
  assert(subs[0].scene_submission==7);
  assert(std::bit_cast<float>(subs[0].arena[68])==2.f); // immutable captured endpoint
  assert(offset==64&&patch.size()==28);
  assert(std::bit_cast<float>(patch[4])==4.f); // actual private midpoint words
  assert(lookup(subs[0].commands[0])==kRaster);
  if(throw_now)throw std::runtime_error("private allocation");
  return !fail;
 }
};
auto g_replay=std::make_unique<Probe>();
'''
    unit=unit.replace('int main() {',support+consumer+'\nint main() {')
    checks=r'''
    g_bench.subs={original,original,original};
    auto next=second;next.submission=9;
    g_bench.subs[0].scene={first};g_bench.subs[2].scene={next};
    g_bench.subs[1].scene_submission=8;g_bench.subs[2].scene_submission=9;
    assert(!verify_owned_motion_prefix(pair)&&!g_replay->calls); // no sealed boundary
    g_replay_first_frame_end=3;
    assert(!verify_owned_motion_prefix(pair)&&!g_replay->calls); // no later endpoint
    g_replay_first_frame_end=2;
    assert(verify_owned_motion_prefix(pair)&&g_replay->calls==1);
    assert(g_bench.subs[0].arena==original.arena);
    g_replay->fail=true;assert(!verify_owned_motion_prefix(pair));
    assert(g_bench.subs[0].arena==original.arena);g_replay->fail=false;
    fence_ok=false;assert(!verify_owned_motion_prefix(pair));fence_ok=true;
    assert(g_bench.subs[0].arena==original.arena);
    reset_on_fence=true;assert(!verify_owned_motion_prefix(pair));reset_on_fence=false;
    --ps2::at1_scene_provenance::minimum_serial;
    g_replay->throw_now=true;bool threw=false;
    try{verify_owned_motion_prefix(pair);}catch(const std::runtime_error&){threw=true;}
    assert(threw&&g_bench.subs[0].arena==original.arena);g_replay->throw_now=false;
    auto calls=g_replay->calls;
    g_bench.subs[2].scene[0].queue_completed=false;
    assert(!verify_owned_motion_prefix(pair)&&g_replay->calls==calls);
    g_bench.subs[2].scene={next};++g_bench.subs[0].scene[0].source.identity.source_frame;
    assert(!verify_owned_motion_prefix(pair)&&g_replay->calls==calls);
    g_bench.subs[0].scene={first};
    g_replay_first_frame_end=0;
    assert(!verify_owned_motion_prefix(pair)&&g_replay->calls==calls);
    g_replay_first_frame_end=2;
    g_bench.subs[2].scene={next,next};
    assert(!verify_owned_motion_prefix(pair)&&g_replay->calls==calls); // ambiguous match
    g_bench.subs[2].scene={second}; // wrong submission receipt
    assert(!verify_owned_motion_prefix(pair)&&g_replay->calls==calls);
    g_bench.subs[1].scene={next};g_bench.subs[1].scene_submission=9;
    g_bench.subs[2].scene.clear();
    assert(!verify_owned_motion_prefix(pair)&&g_replay->calls==calls); // wrong VBlank partition
    g_bench.subs[1].scene.clear();g_bench.subs[1].scene_submission=8;
    g_bench.subs[2].scene.assign(257,next);
    for(auto &receipt:g_bench.subs[2].scene)receipt.source.identity.source_frame=900;
    assert(!verify_owned_motion_prefix(pair)&&g_replay->calls==calls);
    std::cout<<"production runtime prefix handoff, fence/refusal/exception ownership PASS\n";
'''
    unit=unit.replace('auto candidate=sprite_motion_candidate',checks+'\n    auto candidate=sprite_motion_candidate')
    path=tmp_path/'runtime-motion.cpp';path.write_text(unit)
    binary=tmp_path/'runtime-motion';runtime=ROOT/'upstream/runtime/runtime'
    subprocess.run(['g++','-std=c++20','-O1','-g','-Wall','-Wextra','-Werror',
        '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
        '-I'+str(ROOT/'native'),'-I'+str(runtime/'include'),'-I'+str(runtime/'src/gs/gpu'),
        str(path),'-o',str(binary)],check=True)
    subprocess.run([str(binary)],check=True,env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
    # Production-only two-boundary admission and snapshot-before-fence ordering.
    verifier=gpu[gpu.index('void verify_isolated_replay_impl()'):gpu.index('void verify_isolated_replay()')]
    assert verifier.index('latest_pair(*endpoints)')<verifier.index('wait_gpu()')
    assert verifier.index('gpu_completed(')<verifier.index('verify_owned_motion_prefix(*endpoints)')
    assert 'if(ok&&!mismatched&&!mutated&&at1_scene_capture::enabled.load' in verifier
    assert 'if(!g_replay_verify||!at1_scene_capture::enabled.load(std::memory_order_relaxed)||g_vblanks>g_bench.vblank)' in gpu
    vblank=gpu[gpu.index('void flush()'):gpu.index('void wait_idle()')]
    assert vblank.index('submit();')<vblank.index('g_replay_first_frame_end=g_bench.subs.size();')
    assert 'else if(g_vblanks==g_bench.vblank)' in vblank
