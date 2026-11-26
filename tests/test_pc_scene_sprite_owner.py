"""Exact production scene ownership/policy with inert GPU handles, no game assets."""
from pathlib import Path
import os, subprocess, tempfile, unittest
ROOT=Path(__file__).resolve().parents[1]
RUNTIME_INCLUDE=ROOT/'upstream/runtime/runtime/include'
def scope(s,signature):
    start=s.index(signature);p=s.index('{',start);level=1;e=p+1
    while level:
        level+=(s[e]=='{')-(s[e]=='}');e+=1
    return s[start:e]

def portrait_types(h):
    return h[h.index('inline constexpr unsigned kScenePortraitLimit'):h.index('struct SceneBatch {')]

def portrait_state(cpp):
    # Keep the real discard/reset state used by ordinary scene ownership.
    return cpp[cpp.index('constexpr std::size_t kNoPortraitField'):cpp.index('void scene_portrait_record(')]

def source():
    cpp=(ROOT/'upstream/runtime/runtime/src/gs/gpu/hwdraw.cpp').read_text()
    gpu=(ROOT/'upstream/runtime/runtime/src/gs/gpu/gpu.cpp').read_text()
    h=(ROOT/'upstream/runtime/runtime/src/gs/gpu/hwdraw.hpp').read_text()
    prefix='''#include <algorithm>
#include <array>
#include <bit>
#include <bitset>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <memory>
#include <string>
#include <vector>
#include "at1_hud_packets.hpp"
#include "scene_feedback_apron.hpp"
using namespace ps2::gs::gpu::hw;
using WGPUTexture=void*;using WGPUTextureView=void*;using WGPUBindGroup=void*;
namespace os {std::string env(const char*){return {};}}
namespace authored_scene {void invalidate_layout(){}}
struct Gen {
 unsigned id;
 unsigned w=0,h=0;
 void *depth=nullptr,*shadow=nullptr;
 std::weak_ptr<const void> sealed_color{};
 WGPUBindGroup render_group=nullptr;
 std::uint64_t render_gen=0;
 struct SrcGroup {std::uint64_t src=0,gen=0;WGPUBindGroup group=nullptr;};
 SrcGroup src_groups[4]{};
};
'''
    prefix+=scope(h,'struct SceneDisplay {')+';\n'+scope(h,'struct ScenePicture {')+';\n'
    prefix+=scope(cpp,'struct Rect {')+';\n'+scope(cpp,'void pages_of(')+'\n'
    prefix+=h[h.index('using SceneUploadParams'):h.index('void scene_writer(')]
    prefix+=portrait_types(h)
    prefix+=scope(cpp,'std::bitset<512> pages_bytes(')+'\nnamespace live {\nusing Pg=std::bitset<512>;\n'
    prefix+=scope(cpp,'struct Scene {')+' SC;\n'+scope(cpp,'struct DeferredScene {')+' SD, SD2;\n'
    prefix+=scope(cpp,'auto retained_scenes()')+'\n'
    prefix+=portrait_state(cpp)
    prefix+=cpp[cpp.index('constexpr unsigned kSceneCt24MirrorLimit'):cpp.index('struct SceneWork {')]
    prefix+='''
struct LOp {enum {SceneCanvas}; unsigned kind; void *canvas_group, *canvas_scratch;};
struct {
    std::vector<std::unique_ptr<Gen>> retired;
    std::array<std::unique_ptr<Gen>,4> recycled;
    std::vector<LOp> ops;
    std::vector<std::shared_ptr<const void>> authored;
    std::vector<std::shared_ptr<const void>> sealed_colors;
    std::vector<unsigned> vertices, setups, runs;
    unsigned cursor=0, ct24_mirrors=0, owned_lists=0;
    std::uint64_t fringe_lifetime=1, strip_samples=0;
    bool fringe_prepared=false;
} LV;
struct {bool active=false;void clear(){active=false;}} scene_mirrors;
unsigned released_groups=0;
void wgpuBindGroupRelease(WGPUBindGroup group){assert(group);++released_groups;}
namespace memlog { void del_group(WGPUBindGroup group){wgpuBindGroupRelease(group);} }
void wgpuTextureRelease(void *){std::abort();}
'''+scope(cpp,'void scene_refuse(')+'\n'
    for sig in ('Pg scene_pages(', 'Rect scene_ct24_upload(', 'Rect scene_upload_rebase('):
        prefix+=scope(cpp,sig)+'\n'
    prefix+='''std::vector<std::pair<unsigned, Rect>> mirrored;
bool can_mirror = true;
bool scene_mirror_upload(Gen &g, const Rect &rect, const std::uint32_t *u, unsigned bp,
                        unsigned bw, unsigned fmt, SceneUploadParams) {
    const auto r = scene_upload_rebase(rect,u,bp,bw,fmt,SC.logical_w,SC.logical_h);
    if (r.empty() || !can_mirror) return false;
    mirrored.emplace_back(g.id, r); return true;
}
}\n'''
    for signature in ('ScenePicture scene_picture(', 'void scene_extent(', 'void scene_writer('):
        prefix+=h[h.index(signature):h.index(';',h.index(signature))+1]+'\n'
    for sig in ['static void scene_reset_work(', 'void scene_reset()', 'static bool scene_has_content()', 'static void scene_retain_work(', 'void scene_extent(', 'void scene_writer(', 'void scene_submitted()', 'ScenePicture scene_picture(const SceneDisplay &d, bool non_movie_source, bool audit)']:
        prefix+=scope(cpp,sig)+'\n'
    # Execute the actual GPU local-copy intake and check every destination
    # invalidation. The recorded dispatches are inert; no VRAM is synthesized.
    hd=(ROOT/'upstream/runtime/runtime/src/gs/gpu/at1_hd_gpu.inc').read_text()
    prefix+='''namespace hw {using ::scene_writer;}
enum {PSMCT16=2,PSMCT16S=10,PSMT8=19,PSMT4=20,PSMT8H=27,PSMT4HL=36,PSMT4HH=44,PSMZ16=50,PSMZ16S=58};
'''+scope(gpu,'struct Range {')+';\n'
    for sig in ('void page_size(', 'Range pages(', 'template<class Visitor>\nvoid for_each_copy_write_range('):
        prefix+=scope(gpu,sig)+'\n'
    prefix+=scope(hd,'std::uint32_t hd_write_mask(')+'\n'+scope(gpu,'static std::uint32_t fringe_transfer_mask(')+'\n'
    prefix+='''struct State {std::uint64_t bitbltbuf,trxpos,trxreg;};
enum {kWhyCopy,kWhyFlush,kCopyRead,kCopyWrite};
int g_why=0;
bool g_pc_scene=true,g_dec_on=true;
unsigned g_scale=1, copy_dispatches=0;
constexpr unsigned kMemorySize=4u<<20,g_copy_words=1u<<20,g_field_words=1u<<19;
std::bitset<512> render_writes, decode_writes;
void flush_all(){}
void mark_rendered(const Range &r){render_writes|=pages_bytes(r.lo,r.hi);}
void stamp_pages(const Range &r,bool draw){assert(draw);decode_writes|=pages_bytes(r.lo,r.hi);}
namespace stat {constexpr bool g_on=false;void local_copy(unsigned,unsigned,unsigned,unsigned,unsigned,unsigned,unsigned){}}
bool hd_tracking(){return false;}
struct NoHD {
 bool tracking(){return false;}
 void local_copy(const unsigned*,const unsigned*){std::abort();}
 void invalidate(std::uint64_t,std::uint64_t,std::uint32_t){std::abort();}
} g_hd,g_battle_probe;
unsigned push_params(std::initializer_list<unsigned>){return 0;}
void dispatch_linear(int kind,unsigned,unsigned){assert(kind==kCopyRead || kind==kCopyWrite);++copy_dispatches;}
'''+scope(gpu,'void local_copy(const State &s)')+'\n'
    # Run the exact production full-clear test and post-admission bookkeeping.
    # GPU pipelines/resources and draw acceptance are NOT modeled here.
    batch=scope(cpp,'void scene_batch(')
    full_surface=batch.index('        const bool full_surface =')
    overwrite=batch.index('        const bool overwrite = full_clear(r, s, l);')
    geometry=batch.index('        auto dx =',overwrite)
    accounting=batch.index('        if (overwrite) {',geometry)
    end=batch.index('        rgba8_draws +=',accounting)
    prefix+='''using namespace live;
'''+scope(cpp,'bool scene_full_x_scissor(')+'''
struct Look{unsigned ztest=0,mask=7;};
float f(std::uint32_t v){return std::bit_cast<float>(v);}
void account(const std::uint32_t *r,const std::uint32_t *s,Look l={}) {
 struct {unsigned fpsm=1; TitleLayer title_layer=TitleLayer::none;} b;
 const bool feedback=false, bank_copy=false;
 const bool triangle=(r[1]&3u)==0;
 unsigned rgba8_draws=0, ct16_effects=0;
 [[maybe_unused]] bool color_initialized=false;
 // This fixture does not supply an authenticated whole-image descriptor.
 const auto title_direct=[](const std::uint32_t *,const std::uint32_t *){return false;};
'''+scope(batch,'const auto full_clear =')+';\n'+batch[full_surface:geometry]+batch[accounting:end]+'''(void)rgba8_draws; (void)ct16_effects;
}
'''
    return prefix
class Owner(unittest.TestCase):
    def test_production_owner(self):
        with tempfile.TemporaryDirectory() as temp:
            p=Path(temp);s=source()+(ROOT/'tests/pc_scene_sprite_owner.inc').read_text()
            (p/'test.cpp').write_text(s)
            subprocess.run(['g++','-std=c++20','-O1','-UNDEBUG','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(RUNTIME_INCLUDE),'-I'+str(ROOT/'upstream/runtime/runtime/src/gs/gpu'),str(p/'test.cpp'),'-o',str(p/'test')],check=True)
            subprocess.run([str(p/'test')],check=True,env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0'))
if __name__=='__main__':unittest.main()
