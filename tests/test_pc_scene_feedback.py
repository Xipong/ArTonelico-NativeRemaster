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
 c+=scope(s,'struct PipelineSite {')+';\n'
 for sig in ['bool scene_ct24_dest_alpha(','bool blend_of(','Look classify(','bool scene_overbright_source_over(','void use_gs_source_over(']:
  if sig in s:c+=scope(s,sig)+'\n'
 c+=scope(h,'struct SceneBatch {')+';\n'
 c+='namespace hw {\n'+next(x.split(' //')[0] for x in h.splitlines() if 'kSceneStaticTexture =' in x)+'\n}\n'
 c+='''namespace live {
using Pg=std::bitset<512>;
std::uint64_t g_scene_shadow_bytes=0;
struct Gen{void *shadow=nullptr,*shadow_view=nullptr;};
'''+scope(s,'struct Scene {')+' SC;\n'+scope(s,'struct DeferredScene {')+' SD;\n'
 c+='''struct Run{unsigned first_vertex=0,vertices=0,shapes=0;Look look;unsigned scissor[4]{};std::vector<std::uint8_t>counts;};
struct LOp {enum Kind{Draw,Copy}kind;unsigned after=0,rect[4]{},run_first=0,run_count=0;Gen *g=nullptr,*src=nullptr;bool scene=false,clear=false;};
struct Vtx{float x=0;};
struct {std::vector<Vtx>vertices;std::vector<unsigned>setups;std::vector<Run>runs;std::vector<LOp>ops;unsigned at=0;std::uint64_t bytes=0,cap_bytes=1ull<<30;} LV;
'''+ '\n'.join(scope(s,x) for x in ('LOp &push_op(','void scene_refuse(','std::uint32_t scene_edge(',
 'float scene_project_x(','std::uint32_t scene_projected_edge(','std::uint32_t scene_x_edge(','bool scene_full_x_scissor('))+'\n'
 c+='''bool inter(const Rect&a,const Rect&b){return a.x0<=b.x1&&a.x1>=b.x0&&a.y0<=b.y1&&a.y1>=b.y0;}
Pg scene_pages(unsigned,unsigned,unsigned,const Rect&){Pg p;p.set(1);return p;}
std::unique_ptr<Gen> make_gen(unsigned,unsigned,unsigned,unsigned){return std::make_unique<Gen>();}
void make_shadow(Gen&g,bool=false){g.shadow=g.shadow_view=&g;}
bool decodable_of(const unsigned*){return true;}
bool pipelines_ok(const Look&, const PipelineSite&){return true;}
bool scene_texture_ok(const unsigned*s,const unsigned*,std::span<const unsigned>,std::span<const unsigned>){return !(s[0]&2);}
bool scene_indexed_point_sprite(const unsigned*,const unsigned*,bool){return false;}
bool scene_static_sprite_bounds(const unsigned*,const unsigned*,bool,const Pg&,std::array<unsigned,2>&){return false;}
unsigned scene_point_span(float,float,float,float){return 0;}
bool scene_discrete_shape_ok(const unsigned*,const unsigned*r){return (r[1]&255)<2;}
void scene_discrete_shape_vertices(const unsigned*,unsigned){std::abort();}
void scene_discrete_target_edges(std::size_t,unsigned,unsigned,unsigned,unsigned){std::abort();}
void scene_shape_vertices(const unsigned*r,unsigned){LV.vertices.resize(LV.vertices.size()+((r[1]&3)?6:3));}
void scene_feedback_target_edges(std::size_t,const unsigned*,bool){}
'''+ '\n'.join(scope(s,x)+( ';' if x.endswith('{') else '') for x in (
 'struct UsedTex {','bool used_rect(','bool scene_replacement_payload(','bool scene_identity_feedback(',
 'std::int32_t scene_feedback_shift(','bool scene_translated_feedback(','bool scene_feedback_phase(',
 'bool scene_bilinear_feedback(','bool scene_feedback_copy(','bool scene_sprite_destination(','bool scene_material_af(','struct SceneCt16 {','bool scene_ct16_effect('))+'\n}\n'+scope(s,'void scene_batch(')+'\n'
 return c
class Test(unittest.TestCase):
 def test_batch(self):
  code=source()+(ROOT/'tests/pc_scene_feedback.inc').read_text()
  with tempfile.TemporaryDirectory() as d:
   p=Path(d);(p/'t.cpp').write_text(code)
   subprocess.run(['g++','-std=c++20','-O1','-fsanitize=address,undefined','-no-pie',str(p/'t.cpp'),'-o',str(p/'t')],check=True)
   subprocess.run([str(p/'t')],check=True,env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0'))
 def test_snapshot_handoff(self):
  s=(ROOT/'upstream/runtime/runtime/src/gs/gpu/gpu.cpp').read_text()
  h=(ROOT/'upstream/runtime/runtime/src/gs/gpu/hwdraw.hpp').read_text()
  begin=s.index('    const std::uint32_t snapshot = snapshot_batch(prims, snapshot_lo, snapshot_hi);')
  end=s.index('    const std::uint32_t param = push_params(',begin)
  code="""#include <cstdint>
#include <vector>
#include <span>
#include <cassert>
namespace hw {
"""+scope(h,'struct SceneBatch {')+""";
bool seen=false,frozen=false,requires_mip=false;void scene_position(unsigned p){assert(p==0);}
void scene_batch(const SceneBatch&b,bool mip,unsigned hd,std::span<const unsigned>){seen=true;frozen=b.frozen_snapshot;requires_mip=mip;assert(hd==~0u&&b.frame==42);}
}
struct {std::vector<unsigned>prims{0},setups=std::vector<unsigned>(40),mips=std::vector<unsigned>(8);unsigned fbp=0,fbw=0,fpsm=0,zbp=0,zpsm=0;bool zte=false,zwrite=false,any_mip=false;int minx=0,miny=0,maxx=0,maxy=0;}b;
std::vector<unsigned>g_commands,g_arena;bool g_pc_scene=true;constexpr unsigned kSetupWords=40,kMipWords=8;
unsigned lo=0,hi=0;unsigned snapshot_batch(unsigned,unsigned&a,unsigned&z){a=lo;z=hi;return hi-lo;}
std::uint64_t frame_count(){return 42;}
struct GifWork { enum { scene }; struct Scope { explicit Scope(int) {} }; };
"""+scope(s,'bool scene_requires_mip_selection(')+"""
void handoff(){unsigned prims=1,hd_offset=~0u, snapshot_lo=0,snapshot_hi=0;
"""+s[begin:end]+"""}
int main(){
 for(auto pair:{std::pair{0u,0u},std::pair{7u,8u},std::pair{42u,42u}}){
  lo=pair.first;hi=pair.second;hw::seen=false;handoff();assert(hw::seen&&hw::frozen==(hi>lo)&&!hw::requires_mip);
 }
 b.any_mip=true;b.setups[0]=2u|16384u;
 const auto tex1=[](bool fixed,unsigned max_level,unsigned mag,unsigned min,unsigned k){
  return 0x80000000u|unsigned(fixed)|(max_level<<1)|(mag<<4)|(min<<5)|(k<<16);
 };
 const auto route=[](unsigned word,bool gs){b.mips[0]=word;hw::seen=false;handoff();assert(hw::seen&&hw::requires_mip==gs);};
 route(tex1(true,6,1,2,0),false); // fixed K=0: uses MMAG even with mip levels and another MMIN
 route(tex1(true,6,1,2,0xfff),false); // signed negative K=-1/16
 route(tex1(true,6,1,2,1),true); // positive LOD can select another level or filter
 route(tex1(false,6,1,4,0),true); // same filter does not make real mip levels equivalent
 route(tex1(false,0,1,5,0),false); // no levels and filter identical on either side of LOD zero
 route(tex1(false,0,1,0,0),true); // different filters, despite no levels
 route(tex1(true,0,0,0,0),true); // producer's MMAG does not match the native setup
 b.mips.pop_back();handoff();assert(hw::requires_mip); // incomplete metadata falls back
 g_pc_scene=false;hw::seen=false;handoff();assert(!hw::seen);
}
"""
  with tempfile.TemporaryDirectory() as d:
   p=Path(d);(p/'t.cpp').write_text(code)
   subprocess.run(['g++','-std=c++20','-O1','-fsanitize=address,undefined','-no-pie',str(p/'t.cpp'),'-o',str(p/'t')],check=True)
   subprocess.run([str(p/'t')],check=True,env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0'))
if __name__=='__main__':unittest.main()
