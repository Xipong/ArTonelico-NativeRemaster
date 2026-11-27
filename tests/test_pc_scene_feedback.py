"""Real scene_batch ordering/rollback and identity admission with inert GPU stubs."""
from pathlib import Path
import subprocess,tempfile,os,shlex,unittest
from test_pc_scene_sprite_owner import RUNTIME_INCLUDE, portrait_state, portrait_types, scope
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
#include "at1_battle_numbers.hpp"
#include "at1_hud_packets.hpp"
#include "at1_battle_numbers.hpp"
#include "sprite_texture_bounds.hpp"
#include "scene_bank_copy.hpp"
#include "scene_feedback_apron.hpp"
using namespace ps2::gs::gpu::hw;
constexpr unsigned kPrimWords=28,kSetupWords=40,kHwSetup=48;
using WGPUTexture=void*;using WGPUTextureView=void*;using WGPUBuffer=void*;using WGPUBindGroup=void*;
float f(unsigned v){return std::bit_cast<float>(v);}float g_round=.496f;
constexpr bool g_dual=false;
'''
 for sig in ['enum Factor {','struct Look {','struct Rect {']:
  c+=scope(s,sig)+';\n'
 c+=scope(s,'struct PipelineSite {')+';\n'
 for sig in ['bool scene_ct24_dest_alpha(','bool blend_of(','Look classify(','bool scene_overbright_source_over(','void use_gs_source_over(','bool split_draws(']:
  if sig in s:c+=scope(s,sig)+'\n'
 c+=portrait_types(h)+scope(h,'struct SceneBatch {')+';\n'
 c+='namespace hw {\n'+'\n'.join(x.split(' //')[0] for x in h.splitlines() if any(
     flag+' =' in x for flag in ('kSceneStaticTexture', 'kSceneRenderedTexture')))+'\n}\n'
 c+='''namespace live {
using Pg=std::bitset<512>;
std::uint64_t g_scene_shadow_bytes=0;
struct Gen{std::uint64_t id=0;int w=0,h=0;void *shadow=nullptr,*shadow_view=nullptr;};
'''+scope(s,'struct Scene {')+' SC;\n'+scope(s,'struct DeferredScene {')+' SD, SD2;\n'+scope(s,'auto retained_scenes()')+'\n'
 c+=portrait_state(s)+'''// The feedback cases have no portrait tickets. Do not silently drop one.
[[noreturn]] void scene_portrait_record(const ScenePortrait&, const PortraitPiece*) {
    std::fputs("unexpected portrait ticket in feedback fixture\\n", stderr);
    std::abort();
}
'''+scope(s,'struct PortraitIntake {')+';\n'
 c+=scope(s,'struct LOp {')+';\n'+scope(s,'struct Run {')+';\n'+'''struct Vtx{float x=0,y=0;unsigned si=0;float z=0;};
struct {std::vector<Vtx>vertices;std::vector<unsigned>setups;std::vector<Run>runs;std::vector<LOp>ops;unsigned at=0;std::uint64_t bytes=0,cap_bytes=1ull<<30,fringe_lifetime=1; struct { unsigned scale=1; } ctx;} LV;
'''+ '\n'.join(scope(s,x) for x in ('LOp &push_op(','void scene_refuse(','std::uint32_t scene_edge(',
 'float scene_project_x(','std::uint32_t scene_projected_edge(','std::uint32_t scene_x_edge(','bool scene_full_x_scissor('))+'\n'
 c+='''bool inter(const Rect&a,const Rect&b){return a.x0<=b.x1&&a.x1>=b.x0&&a.y0<=b.y1&&a.y1>=b.y0;}
Pg scene_pages(unsigned bp,unsigned,unsigned,const Rect&){Pg p;p.set((bp/32u)%512u);return p;}
std::unique_ptr<Gen> make_gen(unsigned w,unsigned h,unsigned,unsigned){
    static std::uint64_t next=0; auto g=std::make_unique<Gen>();g->id=++next;g->w=int(w);g->h=int(h);return g;
}
Gen *writable_scene(Gen *g,bool=false){return g;}
void make_shadow(Gen&g,bool=false){g.shadow=g.shadow_view=&g;}
bool decodable_of(const unsigned*){return true;}
bool pipelines_ok(const Look&, const PipelineSite&){return true;}
bool fixture_indexed_texture=false;
bool scene_texture_ok(const unsigned*s,const unsigned*,std::span<const unsigned>,std::span<const unsigned>){
    return !(s[0]&2)||(fixture_indexed_texture&&s[14]==0x13&&s[16]==2);
}
bool scene_indexed_point_sprite(const unsigned*,const unsigned*,bool){return false;}
bool scene_static_sprite_bounds(const unsigned*,const unsigned*,bool,const Pg&,std::array<unsigned,2>&){return false;}
unsigned scene_point_span(float,float,float,float){return 0;}
bool scene_discrete_shape_ok(const unsigned*,const unsigned*r){return (r[1]&255)<2;}
void scene_discrete_shape_vertices(const unsigned*,unsigned){std::abort();}
void scene_discrete_target_edges(std::size_t,unsigned,unsigned,unsigned,unsigned){std::abort();}
void scene_shape_vertices(const unsigned*r,unsigned si){LV.vertices.resize(LV.vertices.size()+((r[1]&3)?6:3),{0,0,si});}
void scene_feedback_target_edges(std::size_t,const unsigned*,bool){}
'''+ '\n'.join(scope(s,x)+( ';' if x.endswith('{') else '') for x in (
 'struct UsedTex {','bool used_rect(','bool scene_replacement_payload(','bool scene_identity_feedback(',
 'std::int32_t scene_feedback_shift(','bool scene_translated_feedback(','bool scene_feedback_phase(',
 'bool scene_bilinear_feedback(','bool scene_feedback_copy(','bool scene_sprite_destination(','bool scene_material_af(','struct SceneEffect {'))+'\n'
 start=s.index('constexpr auto kNativeCt16Sample =')
 c+=s[start:s.index('\n',start)]+'\n'+scope(s,'bool scene_native_effect_matches(')+'\n'+scope(s,'bool scene_disjoint_effect(')+'\n}\n'
 c+=scope(s,'static std::array<std::uint32_t,5> fringe_target_of(')+'\n'
 c+='''FringePosition scene_fringe_position(const FringeMaterial&,const std::uint32_t* = nullptr){std::abort();}
bool preflight_fringe(const SceneBatch&,const Rect&,Look&){std::abort();}
bool append_fringe(const FringeCandidate&,const Look&){std::abort();} // covered by the real fringe WGPU fixture
'''
 c+='\n'.join(scope(s,sig) for sig in ('static bool scene_has_content()', 'static void scene_retain_work(', 'static bool scene_no_attachment_write(', 'void scene_batch('))+'\n'
 return c
class Test(unittest.TestCase):
 def test_batch(self):
  code=source()+(ROOT/'tests/pc_scene_feedback.inc').read_text()
  with tempfile.TemporaryDirectory() as d:
   p=Path(d);(p/'t.cpp').write_text(code)
   gpu = ROOT/'upstream/runtime/runtime/src/gs/gpu'
   subprocess.run([*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-fsanitize=address,undefined','-no-pie','-I'+str(gpu),'-I'+str(RUNTIME_INCLUDE),str(p/'t.cpp'),'-o',str(p/'t')],check=True)
   subprocess.run([str(p/'t')],check=True,env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0'))
 def test_mixed_source_over_setups(self):
  code=source()+r'''
int main(int argc,char **argv) {
 using namespace live;
 assert(argc==3);
 const std::array<unsigned,2> alpha{
     unsigned(std::strtoul(argv[1],nullptr,10)),unsigned(std::strtoul(argv[2],nullptr,10))};
 SC.width=1280;SC.height=896;SC.logical_w=640;SC.logical_h=448;SC.widescreen=true;
 fixture_indexed_texture=true; // texture upload is inert; batch material selection is real
 std::array<unsigned,2*kSetupWords> setups{};
 std::array<unsigned,3*kPrimWords> prims{};
 for(unsigned i=0;i<2;++i) {
  auto *s=setups.data()+i*kSetupWords;
  s[0]=2048;s[3]=1;s[10]=639u<<16;s[11]=447u<<16;s[23]=0xffffff;
 }
 // Both sprites share a bilinear T8/CT16 source-over material. TEXA is 128,
 // so their vertex alphas straddle the hardware blend factor's upper bound.
 auto *s=setups.data()+kSetupWords;
 s[0]|=2|8|16|8192|16384;s[7]=0x44u<<12;
 s[12]=128;s[13]=2;s[14]=0x13;s[15]=7|(7u<<8);s[16]=2;s[20]=0x8080;
 for(unsigned i=0;i<3;++i) {
  auto *r=prims.data()+i*kPrimWords;
  r[0]=i?1:0;r[1]=1;
  r[4]=std::bit_cast<unsigned>(i?float(20+i*60):0.f);
  r[5]=std::bit_cast<unsigned>(i?50.f:0.f);
  r[6]=std::bit_cast<unsigned>(i?32.f:640.f);
  r[7]=std::bit_cast<unsigned>(i?32.f:448.f);
  r[18]=r[19]=std::bit_cast<unsigned>(512.f);
  r[13]=((i?alpha[i-1]:128u)<<24)|0x808080;
 }
 SceneBatch b{};
 b.prims=prims.data();b.prim_count=3;b.setups=setups.data();b.setup_count=2;
 b.fbw=10;b.fpsm=1;b.maxx=639;b.maxy=447;
 scene_batch(b,false,~0u,{});
 assert(SC.valid&&LV.vertices.size()==18);
 unsigned snapshots=0;
 for(unsigned i=0;i<alpha.size();++i) {
  const bool overbright=alpha[i]>128;
  const unsigned first=(i+1)*6,si=LV.vertices[first].si;
  // fs() needs As/128 for ordinary blending and raw alpha for the ordered
  // source-over shader. A later shape must not change an earlier one's flag.
  assert(LV.setups[si*kHwSetup+40]==unsigned(!overbright));
  const auto run=std::find_if(LV.runs.begin(),LV.runs.end(),[&](const Run &r){
   return first>=r.first_vertex&&first<r.first_vertex+r.vertices;
  });
  assert(run!=LV.runs.end()&&run->look.gs_source_over==overbright);
  assert(run->counts.empty()!=split_draws(run->look));
  snapshots+=overbright;
 }
 assert(std::count_if(LV.ops.begin(),LV.ops.end(),[](const LOp &op){return op.kind==LOp::Copy;})==snapshots);
 if(!snapshots) {
  assert(LV.vertices[6].si==LV.vertices[12].si);
  assert(LV.setups.size()==2*kHwSetup); // ordinary draws retain the shared material
 }
}
'''
  with tempfile.TemporaryDirectory() as d:
   p=Path(d);(p/'t.cpp').write_text(code)
   gpu=ROOT/'upstream/runtime/runtime/src/gs/gpu'
   subprocess.run(['g++','-std=c++20','-O1','-fsanitize=address,undefined','-no-pie','-I'+str(gpu),'-I'+str(RUNTIME_INCLUDE),str(p/'t.cpp'),'-o',str(p/'t')],check=True)
   for alpha in ((64,192),(192,64),(64,128)):
    with self.subTest(alpha=alpha):
     subprocess.run([str(p/'t'),*map(str,alpha)],check=True,env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0'))
 def test_snapshot_handoff(self):
  s=(ROOT/'upstream/runtime/runtime/src/gs/gpu/gpu.cpp').read_text()
  h=(ROOT/'upstream/runtime/runtime/src/gs/gpu/hwdraw.hpp').read_text()
  flush=scope(s,'void flush_batch() {')
  # Keep the real handoff and count proof. HD materials no longer compact
  # numeric GS sprites; the unrelated command/texture snapshot work is stubbed.
  prepare=flush[flush.index('    std::uint32_t prims ='):flush.index('    // The tile lists')]
  begin=flush.index('    const std::uint32_t snapshot = snapshot_batch(prims, snapshot_lo, snapshot_hi);')
  scene_block=scope(flush,'if (g_pc_scene && !no_wave) {')
  end=flush.index(scene_block,begin)+len(scene_block)
  code="""#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <vector>
#include <span>
#include <cassert>
#include "at1_battle_numbers.hpp"
#include "at1_hud_packets.hpp"
#include "at1_battle_numbers.hpp"
#include "at1_q38_source.hpp"
using WGPUTexture=void*;using WGPUTextureView=void*;
namespace q38_source=ps2::q38_source;
namespace battle_numbers=::at1::battle_numbers;
namespace hw {
"""+portrait_types(h)+scope(h,'struct SceneBatch {')+""";
bool seen=false,frozen=false,requires_mip=false,ordinals_valid=false,party_ordinals_valid=false;
unsigned fringe=~0u;
std::vector<ScenePortrait> tickets;
std::vector<ScenePartySprite> party_tickets;
std::vector<unsigned> sprite_ids;
void scene_position(unsigned p){assert(p==0);}
void scene_batch(const SceneBatch&b,bool mip,unsigned hd,std::span<const unsigned>){
 seen=true;frozen=b.frozen_snapshot;requires_mip=mip;ordinals_valid=b.portrait_ordinals_valid;
 fringe=b.fringe?b.fringe->neighbour:~0u;
 tickets.assign(b.portraits.begin(),b.portraits.end());assert(hd==~0u&&b.frame==42);
 party_ordinals_valid=b.party_ordinals_valid;
 party_tickets.assign(b.party.begin(),b.party.end());
 sprite_ids.clear();
 for(unsigned i=0;i<b.prim_count;++i) sprite_ids.push_back(b.prims[i*28+24]);
}
}
constexpr unsigned kPrimWords=28,kSetupWords=40,kMipWords=8;
"""+scope(s,'struct BatchFringe {')+""";
struct Batch {
 std::array<unsigned,4*kPrimWords> prims{};
 """+scope(s,'struct SceneOnlySprite {')+""";
 std::vector<SceneOnlySprite> scene_only;
 std::vector<unsigned> setups=std::vector<unsigned>(kSetupWords),mips=std::vector<unsigned>(kMipWords);
 std::array<hw::ScenePortrait,hw::kScenePortraitLimit> portraits{};
 unsigned portrait_count=0;bool portrait_overflow=false;
 std::array<hw::ScenePartySprite,160> party{};
 unsigned party_count=0;bool party_overflow=false;
 BatchFringe fringe;
 unsigned fbp=0,fbw=0,fpsm=0,zbp=0,zpsm=0;bool zte=false,zwrite=false,any_mip=false;
 int minx=0,miny=0,maxx=0,maxy=0;
} b;
std::vector<unsigned>g_commands,g_arena;bool g_pc_scene=true;
enum class WaveProbe { none, off };
WaveProbe wave_probe(){return WaveProbe::none;}
bool wave_batch(const Batch&,unsigned,unsigned){return false;} // real GPU and interleaved readers covered by wave_surface_wgpu.cpp
struct DenseEffectOwner {bool target=false;} g_dense_effect;
hw::NativeEffect dense_effect_input(const Batch&,const DenseEffectOwner&){return {};}
void trace_effect_shape(const Batch&,unsigned,const hw::NativeEffect&,bool,bool){}
DenseEffectOwner plan_dense_effect(const Batch&,unsigned,bool){return {};}
DenseEffectOwner plan_dense_classic(const Batch&,bool){return {};}
unsigned mip_offset=~0u;
void revalidate_batch_fringe(Batch&,unsigned,std::size_t,unsigned,unsigned){} // actual proof covered by the fringe fixture
unsigned lo=0,hi=0;unsigned snapshot_batch(unsigned,unsigned&a,unsigned&z){a=lo;z=hi;return hi-lo;}
std::uint64_t frame_count(){return 42;}
struct GifWork { enum { hd, scene }; struct Scope { explicit Scope(int) {} }; };
struct {bool batch=false; hw::TitleLayer batch_layer{};} g_title_backdrop;
unsigned g_serial=0;
unsigned title_material(unsigned){std::abort();}
unsigned plan_hd(unsigned){return ~0u;}
"""+scope(s,'bool scene_requires_mip_selection(')+'\n'+scope(s,'static const BatchFringe *planned_batch_marker(')+'\n'+scope(s,'static const hw::SceneFringe *planned_batch_fringe(')+"""
void handoff(){unsigned snapshot_lo=0,snapshot_hi=0;
"""+prepare+flush[begin:end]+""" (void)snapshot;
}
int main(){
 for(auto pair:{std::pair{0u,0u},std::pair{7u,8u},std::pair{42u,42u}}){
  lo=pair.first;hi=pair.second;hw::seen=false;handoff();
  assert(hw::seen&&hw::frozen==(hi>lo)&&!hw::requires_mip&&hw::tickets.empty()&&hw::ordinals_valid);
  assert(hw::party_tickets.empty()&&hw::party_ordinals_valid);
 }
 using at1::hud_packets::Family;
 const std::array<hw::ScenePortrait,2> expected{{
  {0,{48,9,Family::portrait_left,4,0x123456789ull,0x123456789ull,21,8,{640,448,1280,896,13},{91,0,1}}},
  {2,{128,9,Family::portrait_left,4,0x234567890ull,0x234567890ull,21,8,{640,448,1280,896,13},{91,1,1}}}
 }};
 std::copy(expected.begin(),expected.end(),b.portraits.begin());b.portrait_count=expected.size();
 const auto expect_tickets=[&](bool valid){
  hw::seen=false;handoff();
  assert(hw::seen&&hw::frozen==(hi>lo)&&!hw::requires_mip);
  assert(hw::ordinals_valid==valid&&hw::tickets.size()==expected.size());
  for(unsigned i=0;i<expected.size();++i){
   assert(hw::tickets[i].primitive==expected[i].primitive);
   const auto &got=hw::tickets[i].source,&want=expected[i].source;
   assert(got.offset==want.offset&&got.owner==want.owner&&got.family==want.family&&got.reserved==want.reserved);
   assert(got.original==want.original&&got.actual==want.actual&&got.frame==want.frame&&got.epoch==want.epoch);
   assert(got.display==want.display&&got.portrait==want.portrait);
  }
 };
 expect_tickets(true);
 lo=7;hi=8;expect_tickets(true);
 b.portrait_overflow=true;expect_tickets(false);b.portrait_overflow=false;
 expect_tickets(true);b.portrait_count=0;
 const hw::ScenePartySprite expected_party{2,{{91,42,8,{640,448,1280,896,13}},3,true}};
 b.party[0]=expected_party;b.party_count=1;
 const auto expect_party=[&](bool valid){
  assert(hw::party_ordinals_valid==valid&&hw::party_tickets.size()==1);
  const auto &got=hw::party_tickets.front();
  assert(got.primitive==expected_party.primitive&&got.part.ticket==expected_party.part.ticket);
  assert(got.part.ordinal==expected_party.part.ordinal&&got.part.card==expected_party.part.card);
 };
 handoff();expect_party(true);
 b.party_overflow=true;handoff();expect_party(false);b.party_overflow=false;
 b.fringe.present=true;b.fringe.scene.neighbour=2;handoff();assert(hw::fringe==2);
 b.prims[2*kPrimWords+2]=1;handoff();assert(hw::fringe==~0u);b.prims[2*kPrimWords+2]=0;
 b.fringe.present=false;
 for(unsigned i=0;i<4;++i) b.prims[i*kPrimWords+24]=i+1;
 for(auto [before,id]:{std::pair{1u,81u},std::pair{1u,82u},std::pair{4u,99u}}){
  auto& v=b.scene_only.emplace_back();v.before=before;v.shape[24]=id;
 }
 const auto canonical=b.prims;
 handoff();assert((hw::sprite_ids==std::vector<unsigned>{1,81,82,2,3,4,99})&&b.prims==canonical);
 expect_party(false); // scene-only insertion invalidates canonical party ordinals
 b.scene_only.clear();
 handoff();expect_party(true);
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
   subprocess.run([*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-fsanitize=address,undefined','-no-pie','-I'+str(RUNTIME_INCLUDE),str(p/'t.cpp'),'-o',str(p/'t')],check=True)
   subprocess.run([str(p/'t')],check=True,env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0'))
if __name__=='__main__':unittest.main()
