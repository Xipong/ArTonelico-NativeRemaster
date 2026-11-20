"""Exact production scene ownership/policy with inert GPU handles, no game assets."""
from pathlib import Path
import os, subprocess, tempfile, unittest
ROOT=Path(__file__).resolve().parents[1]
def scope(s,signature):
    start=s.index(signature);p=s.index('{',start);level=1;e=p+1
    while level:
        level+=(s[e]=='{')-(s[e]=='}');e+=1
    return s[start:e]
def source():
    cpp=(ROOT/'upstream/runtime/runtime/src/gs/gpu/hwdraw.cpp').read_text()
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
using WGPUTexture=void*;using WGPUTextureView=void*;
namespace os {std::string env(const char*){return {};}}
struct Gen {unsigned id;};
'''
    prefix+=scope(h,'struct SceneDisplay {')+';\n'+scope(h,'struct ScenePicture {')+';\n'
    prefix+=scope(cpp,'struct Rect {')+';\n'+scope(cpp,'void pages_of(')+'\n'
    prefix+=h[h.index('using SceneUploadParams'):h.index('void scene_writer(')]
    prefix+=scope(cpp,'std::bitset<512> pages_bytes(')+'\nnamespace live {\nusing Pg=std::bitset<512>;\n'
    prefix+=scope(cpp,'struct Scene {')+' SC;\n'+scope(cpp,'struct DeferredScene {')+' SD;\n'
    prefix+=cpp[cpp.index('constexpr unsigned kSceneCt24MirrorLimit'):cpp.index('struct SceneWork {')]
    prefix+='''
struct LOp {enum {SceneCanvas}; unsigned kind; void *canvas_group, *canvas_scratch;};
struct {
    std::vector<std::unique_ptr<Gen>> retired;
    std::vector<LOp> ops;
    std::vector<unsigned> vertices, setups, runs;
    unsigned cursor=0, ct24_mirrors=0;
} LV;
struct {bool active=false;void clear(){active=false;}} scene_mirrors;
namespace memlog { void del_group(void *){std::abort();} }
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
    for sig in ['static void scene_reset_work(', 'void scene_reset()', 'void scene_extent(', 'void scene_writer(', 'void scene_submitted()', 'ScenePicture scene_picture(const SceneDisplay &d, bool non_movie_source, bool audit)']:
        prefix+=scope(cpp,sig)+'\n'
    # Run the exact production full-clear test and post-admission bookkeeping.
    # GPU pipelines/resources and draw acceptance are NOT modeled here.
    a=cpp.index('    const auto full_clear =',cpp.index('void scene_batch('));b=cpp.index('    bool opened',a)
    q=cpp.index('        if (full_clear(r, s, l))',b);end=cpp.index('        rgba8_draws +=',q)
    prefix+='''using namespace live;
struct Look{unsigned ztest=0,mask=7;};
float f(std::uint32_t v){return std::bit_cast<float>(v);}
void account(const std::uint32_t *r,const std::uint32_t *s,Look l={}) {
 struct {unsigned fpsm=1;} b;
 const bool triangle=(r[1]&3u)==0;
 unsigned rgba8_draws=0, ct16_effects=0;
 // This fixture does not supply an authenticated whole-image descriptor.
 const auto title_direct=[](const std::uint32_t *,const std::uint32_t *){return false;};
'''+cpp[a:b]+cpp[q:end]+'(void)rgba8_draws; (void)ct16_effects;\n}\n'
    return prefix
class Owner(unittest.TestCase):
    def test_production_owner(self):
        with tempfile.TemporaryDirectory() as temp:
            p=Path(temp);s=source()+(ROOT/'tests/pc_scene_sprite_owner.inc').read_text()
            (p/'test.cpp').write_text(s)
            subprocess.run(['g++','-std=c++20','-O1','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',str(p/'test.cpp'),'-o',str(p/'test')],check=True)
            subprocess.run([str(p/'test')],check=True,env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0'))
if __name__=='__main__':unittest.main()
