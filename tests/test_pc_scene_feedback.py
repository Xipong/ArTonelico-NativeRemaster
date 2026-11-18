"""Real scene_batch ordering/rollback and identity admission with inert GPU stubs."""
from pathlib import Path
import subprocess,tempfile,os,unittest
from test_pc_scene_sprite_owner import scope
ROOT=Path(__file__).resolve().parents[1]
def source():
 s=(ROOT/'upstream/runtime/runtime/src/gs/gpu/hwdraw.cpp').read_text();h=(ROOT/'upstream/runtime/runtime/src/gs/gpu/hwdraw.hpp').read_text()
 c='''#include <algorithm>
#include <array>
#include <bit>
#include <bitset>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <memory>
#include <span>
#include <vector>
constexpr unsigned kPrimWords=28,kSetupWords=40,kHwSetup=48;
using WGPUTexture=void*;using WGPUTextureView=void*;
float f(unsigned v){return std::bit_cast<float>(v);}float g_round=.496f;
'''
 for sig in ['enum Factor {','struct Look {','struct Rect {']:
  c+=scope(s,sig)+';\n'
 for sig in ['bool scene_ct24_dest_alpha(','bool blend_of(','Look classify(']:
  if sig in s:c+=scope(s,sig)+'\n'
 c+=scope(h,'struct SceneBatch {')+';\n'
 c+='''namespace live {
using Pg=std::bitset<512>;
std::uint64_t g_scene_shadow_bytes=0;
struct Gen{void *shadow=nullptr,*shadow_view=nullptr;};
'''+scope(s,'struct Scene {')+' SC;\n'+scope(s,'struct DeferredScene {')+' SD;\n'
 c+='''struct Run{unsigned first_vertex=0,vertices=0,shapes=0;Look look;unsigned scissor[4]{};std::vector<std::uint8_t>counts;};
struct LOp {enum Kind{Draw,Copy}kind;unsigned after=0,rect[4]{},run_first=0,run_count=0;Gen *g=nullptr,*src=nullptr;bool scene=false,clear=false;};
struct {std::vector<unsigned>vertices,setups;std::vector<Run>runs;std::vector<LOp>ops;unsigned at=0;std::uint64_t bytes=0,cap_bytes=1ull<<30;} LV;
'''+scope(s,'LOp &push_op(')+'\n'+scope(s,'void scene_refuse(')+'\n'+scope(s,'std::uint32_t scene_edge(')+'\n'
 c+='''bool inter(const Rect&a,const Rect&b){return a.x0<=b.x1&&a.x1>=b.x0&&a.y0<=b.y1&&a.y1>=b.y0;}
Pg scene_pages(unsigned,unsigned,unsigned,const Rect&){Pg p;p.set(1);return p;}
std::unique_ptr<Gen> make_gen(unsigned,unsigned,unsigned,unsigned){return std::make_unique<Gen>();}
void make_shadow(Gen&g,bool=false){g.shadow=g.shadow_view=&g;}
bool decodable_of(const unsigned*){return true;}
bool pipelines_ok(const Look&){return true;}
bool scene_texture_ok(const unsigned*s,const unsigned*,std::span<const unsigned>){return !(s[0]&2);}
bool scene_indexed_point_sprite(const unsigned*,const unsigned*,bool){return false;}
unsigned scene_point_span(float,float,float,float,bool){return 0;}
bool scene_discrete_shape_ok(const unsigned*,const unsigned*r){return (r[1]&255)<2;}
void scene_discrete_shape_vertices(const unsigned*,unsigned){std::abort();}
void scene_discrete_target_edges(std::size_t,unsigned,unsigned,unsigned,unsigned){std::abort();}
void scene_shape_vertices(const unsigned*r,unsigned){LV.vertices.resize(LV.vertices.size()+((r[1]&3)?6:3));}
'''+scope(s,'bool scene_identity_feedback(')+'\n}\n'+scope(s,'void scene_batch(')+'\n'
 return c
class Test(unittest.TestCase):
 def test_batch(self):
  code=source()+(ROOT/'tests/pc_scene_feedback.inc').read_text()
  with tempfile.TemporaryDirectory() as d:
   p=Path(d);(p/'t.cpp').write_text(code)
   subprocess.run(['g++','-std=c++20','-O1','-fsanitize=address,undefined','-no-pie',str(p/'t.cpp'),'-o',str(p/'t')],check=True)
   subprocess.run([str(p/'t')],check=True,env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0'))
if __name__=='__main__':unittest.main()
