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
    consumer = gpu[gpu.index('struct MidpointPreview {'):gpu.index('\nvoid verify_isolated_replay_impl()', start)]
    formats=gpu[gpu.index('void fmt_words(',gpu.index("// The shader's picture")):gpu.index('\nstd::uint32_t make_setup(')]
    unit = (ROOT/'tests/sprite_translation_cpu.cpp').read_text()
    unit = unit.replace('params,arena;};', 'params,arena;std::vector<ps2::at1_scene_provenance::GpuReceipt> scene;};')
    support = r'''
#include <memory>
#include <filesystem>
#include <string>
#include <span>
#include <stdexcept>
namespace at1_scene_capture=ps2::at1_scene_capture;
namespace at1_scene_provenance=ps2::at1_scene_provenance;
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
using WGPUBuffer=unsigned;
namespace gs {
unsigned address32(unsigned bp,unsigned bw,unsigned x,unsigned y){
 return bp*256+(y*bw*64+x)*4;
}
}
namespace os {
std::FILE *open(const std::string &p,const char *mode){return std::fopen(p.c_str(),mode);}
std::filesystem::path path(const std::string &p){return p;}
}
std::uint64_t wgpuBufferGetSize(WGPUBuffer){return 4u<<20;}
bool fail_copy=false;
bool read_back(WGPUBuffer source,std::uint64_t bytes,void *buffer,std::uint64_t offset){
 if(fail_copy)return false;
 auto *words=static_cast<unsigned *>(buffer);
 assert(!(bytes%4)&&!(offset%4));
 for(std::uint64_t i=0;i<bytes/4;++i)words[i]=(source==1?0x44030201:0x55060504)+((offset/4+i)%2);
 return true;
}
struct Probe {
 unsigned calls=0;bool fail=false,throw_now=false;
 unsigned baselines=0;WGPUBuffer working_buffer=0;
 WGPUBuffer working(unsigned binding){assert(binding==0);return working_buffer;}
 template<class Subs,class Lookup> bool run(const Subs &subs,Lookup lookup,
                                             std::span<const unsigned> patch={},std::size_t offset=0,
                                             std::size_t target=0){
  if(patch.empty()){++baselines;working_buffer=1;return !fail;}
  ++calls;working_buffer=2;assert(subs.size()==2&&target==0);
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
    unit=unit.replace('int main() {',support+formats+consumer+'\nint main(int argc,char **argv) {\nassert(argc==2);')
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
    // The preview baseline and midpoint are both private output bindings.
    auto &receipt=g_bench.subs[0].scene[0];
    receipt.setup[2]=1;fmt_words(0,0,1,receipt.setup.data()+30);
    std::copy(receipt.setup.begin(),receipt.setup.end(),g_bench.subs[0].arena.begin()+96);
    next.setup=receipt.setup;g_bench.subs[2].scene={next};
    MidpointPreview preview;
    assert(verify_owned_motion_prefix(pair,&preview)&&g_replay->baselines==1);
    assert(preview.x==0&&preview.y==0&&preview.width==16&&preview.height==14);
    assert(preview.original[0]==1&&preview.original[1]==2&&preview.original[2]==3);
    assert(preview.midpoint[0]==4&&preview.midpoint[1]==5&&preview.midpoint[2]==6);
    assert(write_midpoint_preview(argv[1],preview,10,11));
    assert(!write_midpoint_preview(argv[1],preview,10,11)); // never overwrite
    auto same=preview;same.midpoint=same.original;
    assert(!write_midpoint_preview(std::string(argv[1])+".same",same,10,11));
    auto invalid=receipt;invalid.setup[3]=2;
    SpritePatch bounds;bounds.words=receipt.shape;
    std::vector<std::uint8_t> rgb{99};
    assert(!read_midpoint_preview(preview,invalid,bounds,1,rgb)&&rgb[0]==99);
    fail_copy=true;
    assert(!read_midpoint_preview(preview,receipt,bounds,1,rgb)&&rgb[0]==99);
    fail_copy=false;
    std::cout<<"production runtime prefix handoff, fence/refusal/exception ownership PASS\n";
'''
    unit=unit.replace('auto candidate=sprite_motion_candidate',checks+'\n    auto candidate=sprite_motion_candidate')
    path=tmp_path/'runtime-motion.cpp';path.write_text(unit)
    binary=tmp_path/'runtime-motion';runtime=ROOT/'upstream/runtime/runtime'
    subprocess.run(['g++','-std=c++20','-O1','-g','-Wall','-Wextra','-Werror',
        '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
        '-I'+str(ROOT/'native'),'-I'+str(runtime/'include'),'-I'+str(runtime/'src/gs/gpu'),
        str(path),'-o',str(binary)],check=True)
    output=tmp_path/"preview.ppm"
    subprocess.run([str(binary),str(output)],check=True,env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
    header, pixels=output.read_bytes().split(b"\n255\n", 1)
    assert b"left=original right=midpoint; source=10->11" in header
    assert header.endswith(b"\n32 14") and len(pixels)==32*14*3
    assert pixels[:3]==bytes([1,2,3]) and pixels[48:51]==bytes([4,5,6])
    assert not (tmp_path/"preview.ppm.same").exists()
    # Production-only two-boundary admission and snapshot-before-fence ordering.
    verifier=gpu[gpu.index('void verify_isolated_replay_impl()'):gpu.index('void verify_isolated_replay()')]
    assert verifier.index('latest_pair(*endpoints)')<verifier.index('wait_gpu()')
    assert verifier.index('gpu_completed(')<verifier.index('verify_owned_motion_prefix(*endpoints,')
    assert verifier.index('if(!read_replay_buffer(live[i]')<verifier.index('write_midpoint_preview(output,preview')
    assert 'if(ok&&!mismatched&&!mutated&&at1_scene_capture::enabled.load' in verifier
    assert 'if(!g_replay_verify||!at1_scene_capture::enabled.load(std::memory_order_relaxed)||g_vblanks>g_bench.vblank)' in gpu
    vblank=gpu[gpu.index('void flush()'):gpu.index('void wait_idle()')]
    assert vblank.index('submit();')<vblank.index('g_replay_first_frame_end=g_bench.subs.size();')
    assert 'else if(g_vblanks==g_bench.vblank)' in vblank
