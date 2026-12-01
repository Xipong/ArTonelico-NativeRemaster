"""CPU witness for snapshot/portrait handoff at the native renderer boundary.

Ordered blending and retained source-memory pixels are exercised by
run_pc_scene_source_over_wgpu.py and test_native_source_memory_runtime.py.
"""
from pathlib import Path
import os
import shlex
import subprocess
import tempfile
import unittest

from test_pc_scene_sprite_owner import RUNTIME, RUNTIME_INCLUDE, portrait_types, scope

ROOT = Path(__file__).resolve().parents[1]
GPU = ROOT / 'upstream/runtime/runtime/src/gs/gpu'


class Test(unittest.TestCase):
 def test_snapshot_handoff(self):
  s = (GPU / 'gpu.cpp').read_text()
  h = (GPU / 'hwdraw.hpp').read_text()
  flush = scope(s, 'void flush_batch() {')
  # Keep the current producer through its real recording entry. Capture the
  # submitted SceneBatch; DMA storage and GPU drawing are outside this test.
  scene_block = scope(flush, 'if (g_pc_scene) {')
  begin = flush.index('    std::uint32_t prims =')
  recording = flush[begin:flush.index(scene_block) + len(scene_block)]
  code = """#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <vector>
#include <span>
#include <cassert>
#include "at1_battle_numbers.hpp"
#include "at1_hud_packets.hpp"
#include "at1_q38_source.hpp"
#include "at1/rgb24_title_layer.hpp"
#include "native_image_binding.hpp"
using At1HalTexture=void*;using At1HalTextureView=void*;
namespace q38_source=ps2::q38_source;
namespace battle_numbers=::at1::battle_numbers;
namespace scene_source=ps2::scene_source;
namespace owned_image=ps2::gs::gpu::hw::native_image;
namespace hw {
namespace native_image=owned_image;
"""+portrait_types(h)+scope(h,'struct SceneBatch {')+""";
bool seen=false,frozen=false,requires_mip=false,ordinals_valid=false,party_ordinals_valid=false;
unsigned fringe=~0u;
std::vector<ScenePortrait> tickets;
std::vector<ScenePartySprite> party_tickets;
std::vector<unsigned> sprite_ids;
std::vector<owned_image::TextureLease> image_leases;
std::vector<std::uint64_t> surface_ids;
void scene_position(unsigned p){assert(p==0);}
void scene_batch(const SceneBatch&b,bool mip,unsigned hd,std::span<const unsigned>){
 seen=true;frozen=b.frozen_snapshot;requires_mip=mip;ordinals_valid=b.portrait_ordinals_valid;
 fringe=b.fringe?b.fringe->neighbour:~0u;
 tickets.assign(b.portraits.begin(),b.portraits.end());assert(hd==~0u&&b.frame==42&&b.input_source==43);
 party_ordinals_valid=b.party_ordinals_valid;
 party_tickets.assign(b.party.begin(),b.party.end());
 image_leases.assign(b.native_images.begin(),b.native_images.end());
 surface_ids.assign(b.surface_sources.begin(),b.surface_sources.end());
 sprite_ids.clear();
 for(unsigned i=0;i<b.prim_count;++i) sprite_ids.push_back(b.prims[i*28+24]);
}
}
constexpr unsigned kPrimWords=28,kSetupWords=40,kMipWords=8;
"""+scope(s,'struct BatchFringe {')+';\n'+scope(s,'struct SpriteImageMaterial {')+""";
struct Batch {
 struct {
  std::array<unsigned,4*kPrimWords> words{};
  const std::size_t begin=0;
  std::size_t size() const {return words.size();}
  const unsigned *data() const {return words.data();}
  unsigned &operator[](std::size_t i) {return words[i];}
 } prims;
 """+scope(s,'struct SceneOnlySprite {')+""";
 std::vector<SceneOnlySprite> scene_only;
 std::vector<SpriteImageMaterial> images;
 std::vector<unsigned> setups=std::vector<unsigned>(kSetupWords),mips=std::vector<unsigned>(kMipWords);
 std::array<hw::ScenePortrait,hw::kScenePortraitLimit> portraits{};
 unsigned portrait_count=0;bool portrait_overflow=false;
 std::array<hw::ScenePortrait,at1::presented_geometry::parts_capacity> pointer_parts{};
 unsigned pointer_count=0;bool pointer_overflow=false;
 std::array<hw::ScenePartySprite,160> party{};
 unsigned party_count=0;bool party_overflow=false;
 """+scope(s,'struct ActorTip {')+""" actor_tip;
 BatchFringe fringe;
 unsigned fbp=0,fbw=0,fpsm=0,zbp=0,zpsm=0;bool zte=false,zwrite=false,any_mip=false;
 int minx=0,miny=0,maxx=0,maxy=0;
} b;
std::vector<unsigned>g_commands,g_arena;bool g_pc_scene=true;
// Address-only imports are outside this handoff fixture; native selectors
// must never invoke that boundary, even when their view was refused.
std::vector<unsigned>g_image_placements;
owned_image::TextureLease bind_native_image(const unsigned*,const unsigned*){std::abort();}
void note_clut_setup(const unsigned*){}
unsigned arena_append(const unsigned*,std::size_t){return 0;}
bool scene_audit_includes(std::uint64_t){return false;}
void revalidate_batch_fringe(Batch&,unsigned,std::size_t,unsigned,unsigned){} // actual proof covered by the fringe fixture
unsigned lo=0,hi=0;void snapshot_batch(unsigned,unsigned&a,unsigned&z){a=lo;z=hi;}
std::uint64_t frame_count(){return 42;}
namespace ps2::gs { std::uint64_t input_source_frame() noexcept {return 43;} }
struct GifWork { enum { hd, scene }; struct Scope { explicit Scope(int) {} }; };
struct {bool batch=false; hw::TitleLayer batch_layer{};} g_title_backdrop;
std::optional<at1::wgpu_scene::RGB24WholeLayer> title_whole_coat(){assert(!g_title_backdrop.batch);return {};}
unsigned g_serial=0;
unsigned title_material(unsigned){std::abort();}
unsigned plan_hd(unsigned){return ~0u;}
""" + '\n'.join(scope(s, signature) for signature in (
      'bool scene_requires_mip_selection(', 'static const BatchFringe *planned_batch_marker(',
      'static const hw::SceneFringe *planned_batch_fringe(', 'static hw::SceneBatch scene_input(',
      'static void record_scene_input(')) + """
void handoff(){ Batch &b = ::b;
""" + recording + """ (void)prim_offset;(void)setup_offset;(void)mip_offset; }
"""
  code += (ROOT / 'tests/pc_scene_feedback.inc').read_text()
  with tempfile.TemporaryDirectory() as d:
   p = Path(d)
   (p / 'handoff.cpp').write_text(code)
   subprocess.run([*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1',
                   '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
                   '-I' + str(ROOT / 'native'), '-I' + str(RUNTIME_INCLUDE), '-I' + str(RUNTIME/'engine/include'), '-I' + str(GPU),
                   str(p / 'handoff.cpp'), '-o', str(p / 'handoff')], check=True, timeout=90)
   subprocess.run([str(p / 'handoff')], check=True, timeout=30,
                  env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0'))

if __name__ == '__main__':
 unittest.main()
