"""Execute production motion scanout, buffer arming and repeat with CPU I/O stand-ins.

This proves ownership, admission and frame ordering, not GPU pixels or presentation safety.
"""
from pathlib import Path
import os
import subprocess
ROOT = Path(__file__).resolve().parents[1]


def test_runtime_scene_motion(tmp_path):
    gpu = (ROOT/'upstream/runtime/runtime/src/gs/gpu/gpu.cpp').read_text()
    start = gpu.index('bool verify_owned_motion_prefix(')
    consumer=gpu[gpu.index('struct MidpointPreview {'):gpu.index('\nvoid verify_isolated_replay_impl()',start)]
    present=gpu[gpu.index('bool present_again()'):gpu.index('double busy_ms()')]
    owned=gpu[gpu.index('struct OwnedMidpointRepeat {'):gpu.index('WGPUBuffer g_scene_pixels')]
    formats=gpu[gpu.index('void fmt_words(',gpu.index("// The shader's picture")):gpu.index('\nstd::uint32_t make_setup(')]
    unit = (ROOT/'tests/sprite_translation_cpu.cpp').read_text()
    unit = unit.replace('params,arena;};', 'params,arena;std::uint64_t scanout_frame{};std::vector<ps2::at1_scene_provenance::GpuReceipt> scene;};')
    support = r'''
#include <memory>
#include <filesystem>
#include <string>
#include <span>
#include <stdexcept>
#include <thread>
#include <cstring>
namespace at1_scene_capture=ps2::at1_scene_capture;
namespace at1_scene_provenance=ps2::at1_scene_provenance;
namespace isolated_replay=ps2::gs::isolated_replay;
using BenchSubmit=Submission;
struct {std::vector<Submission> subs;} g_bench;
std::size_t g_replay_first_frame_end=0;
unsigned g_scale=1,g_tile=16,kRaster=2,kDisplay=3;
unsigned g_field_words=512;
unsigned field_base(unsigned field){return 1024+field*g_field_words;}
bool g_midpoint_repeat_enabled=false,g_scheduled_presentation=true,g_surface=true;
bool g_scheduled_surface_visible=false;
std::atomic<bool> g_present_inflight{false};
std::atomic<std::uint64_t> g_midpoint_source_ack{11},g_pending_present_frame{12};
struct { bool available=true,pc_scene=false,source_viewport_matches=true,widescreen=false;unsigned frame=12;
 unsigned blit[8]{8,8,1536,1024,0}; } g_picture;
struct {bool on=false;} g_overlay;
struct {bool armed(){return false;}bool pending(){return false;}void complete(unsigned,bool){assert(false);}} g_present_capture;
namespace at1::window_ui { int display(){return 1;} }
struct {bool overlay=false;std::array<bool,2> shown(int){return {overlay,false};}} g_window_pictures;
unsigned pipeline_of(const Command &c){return c.pipeline;}
bool fence_ok=true,reset_on_fence=false;
bool wait_gpu(){
 if(reset_on_fence)++ps2::at1_scene_provenance::minimum_serial;
 return fence_ok;
}
using WGPUBuffer=unsigned;
WGPUBuffer g_scratch=1;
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
bool leak_midpoint=false,changed_pending_background=false,stale_old_pose=false;
bool read_back(WGPUBuffer source,std::uint64_t bytes,void *buffer,std::uint64_t offset){
 if(fail_copy)return false;
 auto *words=static_cast<unsigned *>(buffer);
 assert(!(bytes%4)&&!(offset%4));
 if(bytes==256&&(offset==4096||offset==6144)) {
  for(unsigned y=0;y<8;++y)for(unsigned x=0;x<8;++x) {
   const bool newer=offset==6144;
   const unsigned left=newer?6:source==2?4:2;
   const bool actor=x>=left&&x<left+4&&y>=2&&y<6;
   const bool foreground=x==5&&y>=3&&y<5;
   words[y*8+x]=foreground?0xff505050:actor?0xff00ff10:0xff101020;
  }
  if((source==2&&offset==4096&&leak_midpoint)||(offset==6144&&changed_pending_background))words[0]^=1;
  if(source==2&&offset==4096&&stale_old_pose)words[2+3*8]=0xff00ff10;
  return true;
 }
 for(std::uint64_t i=0;i<bytes/4;++i)words[i]=(source==1?0x44030201:0x55060504)+((offset/4+i)%2);
 return true;
}
struct Probe {
 unsigned calls=0;bool fail=false,throw_now=false;
 unsigned baselines=0;WGPUBuffer working_buffer=0;
 WGPUBuffer working(unsigned binding){assert(binding==0||binding==5);return working_buffer;}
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

unsigned g_blit_layout=3,g_device=4,g_blit_params=6,g_surface_width=8,g_surface_height=8,g_render_percent=0;
struct {unsigned minStorageBufferOffsetAlignment=256;} g_video_limits;
unsigned group_releases=0;
std::vector<unsigned> bound_pixels;
using WGPUBindGroup=unsigned;
struct WGPUBindGroupEntry {unsigned binding{},buffer{};std::uint64_t offset{},size{};};
struct WGPUBindGroupDescriptor {unsigned layout{},entryCount{};WGPUBindGroupEntry *entries{};};
#define WGPU_BIND_GROUP_ENTRY_INIT {}
#define WGPU_BIND_GROUP_DESCRIPTOR_INIT WGPUBindGroupDescriptor{}
WGPUBindGroup wgpuDeviceCreateBindGroup(unsigned device,const WGPUBindGroupDescriptor *bd) {
 assert(device==4&&bd->layout==3&&bd->entryCount==2);
 const auto &field=bd->entries[0];
 assert(field.binding==0&&field.buffer==2&&field.offset==4096&&field.size==256);
 assert(bd->entries[1].binding==1&&bd->entries[1].buffer==6&&bd->entries[1].size==32);
 bound_pixels.resize(field.size/4);
 assert(read_back(field.buffer,field.size,bound_pixels.data(),field.offset));
 return 8;
}
void wgpuBindGroupRelease(WGPUBindGroup group){assert(group==8);++group_releases;}
'''
    present_io=r'''
#include "presentation.hpp"
void require_live_device() {}
void flush_all() {}
struct { unsigned size=0; void admit(const char*,unsigned){} } g_live_submissions;
struct LiveStep { enum Point { acquire, present }; LiveStep(Point,const char*,unsigned,unsigned,unsigned){} };
namespace ps2 {unsigned video_options(){return 0;}}
namespace native_video {
struct Rect{int width,height;};
Rect fit(int w,int h,bool){return {w,h};}
unsigned presentation_options(unsigned,bool){return 0;}
}
constexpr unsigned kBlitScene=0x40000000;
namespace post {
void drain(){}
unsigned g_blit[8]{};
bool g_blit_pending=false,g_presented_async=false;
void *g_present_texture=nullptr;
}
struct FakeStatus {unsigned status=0;bool hit(){return false;}};
struct PresentLog{using Clock=std::chrono::steady_clock;};
namespace wt {enum{kAcquire,kPresent};struct Scope{explicit Scope(int){}};}
enum WGPUSurfaceGetCurrentTextureStatus {WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal,
 WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal};
struct WGPUSurfaceTexture {WGPUSurfaceGetCurrentTextureStatus status{};void *texture{};};
#define WGPU_SURFACE_TEXTURE_INIT {}
bool note_acquire(unsigned,double){return false;}
void configure_surface(){assert(false);}
unsigned acquires=0,presents=0;
unsigned surface_image=0;
bool invalidate_during_acquire=false,fail_acquire=false;
void wgpuSurfaceGetCurrentTexture(bool surface,WGPUSurfaceTexture *s){
 assert(surface);++acquires;
 if(invalidate_during_acquire)++at1_scene_provenance::minimum_serial;
 if(!fail_acquire)s->texture=&surface_image;
}
using WGPUTextureView=unsigned;
WGPUTextureView wgpuTextureCreateView(void *tex,void *){assert(tex==&surface_image);return 6;}
void wgpuTextureRelease(void *tex){assert(tex==&surface_image);}
void wgpuTextureViewRelease(unsigned view){assert(view==6);}
constexpr unsigned WGPUStatus_Success=1;
using WGPUStatus=unsigned;
void require_presented(WGPUStatus status,const char*,unsigned){assert(status==WGPUStatus_Success);}
unsigned wgpuSurfacePresent(bool surface){assert(surface);++presents;return WGPUStatus_Success;}
std::vector<std::uint64_t> acks;
std::uint64_t inflight=0;
unsigned g_encoded_window_receipts=0;
bool owns_retained_source=false;
void start_present(std::uint64_t frame,bool retained_source=false){
 assert(!g_present_inflight.exchange(true));inflight=frame;owns_retained_source=retained_source;
}
void acknowledge_present(std::uint64_t frame,bool ok,unsigned=0,bool=true){
 assert(g_present_inflight.exchange(false)&&inflight==frame);
 if(frame){assert(ok);acks.push_back(frame);}
}
bool encoded_owned=false;
void submit_retained_picture(WGPUTextureView target,std::uint64_t frame){
 assert(target==6&&g_present_inflight&&frame==inflight&&post::g_blit_pending);
 encoded_owned=g_use_owned_midpoint;
 assert(owns_retained_source!=encoded_owned); // showing a midpoint does not show the later original
 if(encoded_owned)assert(!frame&&g_owned_midpoint.group==8&&!post::g_blit[2]&&!post::g_blit[3]);
 else assert(post::g_blit[2]==1536&&post::g_blit[3]==1024);
}
'''
    unit=unit.replace('int main() {',support+owned+formats+consumer+present_io+present+'\nint main(int argc,char **argv) {\nassert(argc==2);')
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
    // Verify the actual complete-field admission/readback seam.
    auto &display=g_bench.subs[1];
    display.scanout_frame=11;display.commands={{kDisplay,1,1,0}};
    display.params[0]=0;display.params[1]=1;display.params[2]=0;
    display.params[3]=display.params[4]=0;display.params[5]=display.params[6]=8;
    display.params[7]=0;display.params[8]=1024;display.params[9]=0;
    auto &pending=g_bench.subs[2];
    pending.scanout_frame=12;pending.commands.push_back({kDisplay,1,1,1});
    pending.params.insert(pending.params.end(),display.params.begin(),display.params.end());
    pending.params[64+8]=1536;
    next.shape[2]=(next.shape[2]&0xffff0000u)|6;
    next.shape[3]=(next.shape[3]&0xffff0000u)|9;
    std::copy(next.shape.begin(),next.shape.end(),pending.arena.begin()+64);
    std::copy(next.setup.begin(),next.setup.end(),pending.arena.begin()+96);
    pending.scene={next};
    MidpointScanout scanout;
    assert(verify_owned_motion_prefix(pair,nullptr,&scanout)&&!scanout.verified); // default off
    g_midpoint_repeat_enabled=true;
    assert(verify_owned_motion_prefix(pair,nullptr,&scanout)&&scanout.verified);
    assert(scanout.bytes==256&&scanout.offset==4096&&scanout.frame==11);
    // Identical older source, same authenticated sprite, distinct visible midpoint:
    // neither an unrelated reraster delta nor stale newer background is supported.
    leak_midpoint=true;
    assert(verify_owned_motion_prefix(pair,nullptr,&scanout)&&!scanout.verified);
    leak_midpoint=false;
    changed_pending_background=true;
    assert(verify_owned_motion_prefix(pair,nullptr,&scanout)&&!scanout.verified);
    changed_pending_background=false;
    stale_old_pose=true;
    assert(verify_owned_motion_prefix(pair,nullptr,&scanout)&&!scanout.verified);
    stale_old_pose=false;
    const std::span<const BenchSubmit> prefix(g_bench.subs.data(),2);
    const auto decline=[&]{MidpointScanout unused;assert(!begin_midpoint_scanout(unused,prefix,0,receipt,pair,pending,pending.scene[0],pending));};
    g_midpoint_source_ack=0;decline();g_midpoint_source_ack=11;
    g_pending_present_frame=0;decline();g_pending_present_frame=12;
    g_present_inflight=true;decline();g_present_inflight=false;
    g_picture.frame=13;decline();g_picture.frame=12;
    g_picture.pc_scene=true;decline();g_picture.pc_scene=false;
    g_overlay.on=true;decline();g_overlay.on=false;
    g_window_pictures.overlay=true;decline();g_window_pictures.overlay=false;
    g_scratch=2;decline();g_scratch=1; // failed baseline equality
    display.scanout_frame=10;decline();display.scanout_frame=11;
    for(auto index:{3,4,7,9}){display.params[index]=1;decline();display.params[index]=0;}
    display.params[8]+=4;decline();display.params[8]-=4;
    pending.params[64+7]=1;decline();pending.params[64+7]=0;
    pending.params[64+8]=1024;decline();pending.params[64+8]=1536;
    pending.params[64]=32;decline();pending.params[64]=0; // pending display is not this draw's destination
    ++pending.commands.back().x;decline();--pending.commands.back().x;
    pending.arena[68]^=1;decline();pending.arena[68]^=1; // unverified later draw bounds cannot authorize pixels
    pending.scanout_frame=13;decline();pending.scanout_frame=12;
    ++at1_scene_provenance::minimum_serial;
    decline();
    --at1_scene_provenance::minimum_serial;
    assert(verify_owned_motion_prefix(pair,nullptr,&scanout)&&scanout.verified);
    // The arm binds precisely the validated field and the real timer uses it
    // once, with an untracked token, without touching the retained source.
    arm_midpoint_repeat(scanout);
    const std::array<std::string_view,8> middle={"........","........","....aaaa","....afaa","....afaa","....aaaa","........","........"};
    for(unsigned y=0;y<8;++y)for(unsigned x=0;x<8;++x)
        assert(bound_pixels[y*8+x]==(middle[y][x]=='a'?0xff00ff10:middle[y][x]=='f'?0xff505050:0xff101020));
    assert(present_again()&&encoded_owned&&acks.empty()&&g_pending_present_frame==12);
    assert(acquires==1&&presents==1&&group_releases==1&&!g_owned_midpoint.group&&!g_use_owned_midpoint);
    assert(present_again()&&!encoded_owned&&acks==std::vector<std::uint64_t>{12}&&g_pending_present_frame==0);
    assert(acquires==2&&presents==2&&g_picture.blit[2]==1536&&g_picture.blit[3]==1024);
    // Invalidation after acquire uses the same drawable for the actual source.
    g_pending_present_frame=12;acks.clear();arm_midpoint_repeat(scanout);invalidate_during_acquire=true;
    assert(present_again()&&!encoded_owned&&acks==std::vector<std::uint64_t>{12});
    --at1_scene_provenance::minimum_serial;invalidate_during_acquire=false;
    g_pending_present_frame=12;acks.clear();arm_midpoint_repeat(scanout);fail_acquire=true;
    assert(!present_again()&&acks.empty()&&g_pending_present_frame==12&&!g_owned_midpoint.group);
    std::cout<<"production runtime prefix handoff, fence/refusal/exception ownership PASS\n";
'''
    unit=unit.replace('auto candidate=sprite_motion_candidate',checks+'\n    auto candidate=sprite_motion_candidate')
    path=tmp_path/'runtime-motion.cpp';path.write_text(unit)
    binary=tmp_path/'runtime-motion';runtime=ROOT/'upstream/runtime/runtime'
    subprocess.run(['g++','-std=c++20','-O1','-g','-Wall','-Wextra','-Werror',
        '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
        '-I'+str(ROOT/'native'),'-I'+str(runtime/'include'),'-I'+str(runtime/'src/gs/gpu'),'-I'+str(runtime.parent/'host'),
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
    assert 'g_midpoint_encoded_plain&&!receipts[0].frame&&!receipts[1].frame' in gpu
    source_present=gpu[gpu.index('bool present(const DisplaySource &src'):gpu.index('void suspend_presentation()')]
    assert source_present.index('retire_owned_midpoint();')<source_present.index('g_picture.frame = frame;')

    assert verifier.index('read_replay_buffer(live[i]')<verifier.index('arm_midpoint_repeat(scanout)')
    system=(ROOT/'upstream/runtime/runtime/src/system.cpp').read_text()
    mark=system.index('g_options.on_vblank()')
    assert system.rindex('++g_frames',0,mark)<mark<system.index('hw::vblank_start();',mark)
