#include "at1_capture_source.hpp"
#include "ps2/generated.hpp"
#include <array>
#include <cassert>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <vector>
#include "../../fixtures/ee_ram_only.hpp"
namespace ps2 {
void breakpoint(Cpu&,unsigned){throw std::runtime_error("unexpected breakpoint");}
bool should_yield{};unsigned yields{};
bool preempt(Cpu&){if(should_yield){should_yield=false;++yields;return true;}return false;}

}
using namespace ps2;
namespace {
constexpr unsigned owner=0x1400000,curve=0x1500000,display=0xade9c0,settings=0x8a8a68,stack=0x1e00000,returned=0x12345678;
unsigned checks{},cases{};bool native_execution{};
void check(bool value,const char *why){++checks;if(!value)throw std::runtime_error(why);}
std::vector<std::uint8_t> source_elf,packets;
std::vector<screen_source::Draw> draws;
std::vector<screen_source::TriangleRun> fans;
std::vector<at1::surface_resources::Turn> turns;
std::vector<scene_source::WorldMaterial> materials;
std::string events;
void retail_surface(Cpu&,unsigned);void retail_sdk(Cpu&,unsigned);void retail_size(Cpu&,unsigned);
void retail_mode(Cpu&,unsigned);void retail_rectangle(Cpu&,unsigned);
struct Call {unsigned unit,entry;std::uint64_t a,b;bool operator==(const Call&) const=default;};
std::vector<Call> calls;
unsigned descriptor=0xadeae0+320*25;
void collect_packet(){
 const auto first=ld32(display+4)-kScratchpadBase,bytes=ld32(display)-ld32(display+4);
 check(first<kScratchpadSize && bytes<=8192,"retail source exceeded its bank");
 packets.insert(packets.end(),g_spr+first,g_spr+first+bytes);
}
bool submit(Cpu&,const screen_source::Draw &draw){draws.push_back(draw);events+='D';return true;}
bool submit_run(Cpu&,screen_source::TriangleRun fan){fans.push_back(std::move(fan));events+='F';return true;}
bool target(const at1::surface_resources::Turn &turn){turns.push_back(turn);events+='T';return true;}
bool material(Cpu&,const scene_source::WorldMaterial &value){materials.push_back(value);events+='M';return true;}
void unit_0000(Cpu &c,unsigned entry,unsigned){
 check(!native_execution && (entry==124 || entry==135),"native capture retained video allocation");
 c.r[2].d[0]=0x240;c.pc=c.r[31].w[0];
}
void unit_0001(Cpu &c,unsigned entry,unsigned){
 check(!native_execution && entry==259,"native capture retained packet flush");collect_packet();
 const auto bank=(ld32(display+4)-kScratchpadBase)^8192u;
 st32(display,kScratchpadBase+bank);st32(display+4,kScratchpadBase+bank);st32(display+48,0);c.pc=c.r[31].w[0];
}
void unit_0003(Cpu &c,unsigned entry,unsigned){
 if(entry==138){check(!native_execution,"native capture retained packed descriptor");
  st64(0xadeae0+4*320+32,(10ull<<20)|(std::uint64_t(std::countr_zero(c.r[7].w[0]))<<26)|(8ull<<30)|(1ull<<34));
  c.pc=c.r[31].w[0];return;
 }
 check(entry==175 || entry==231 || entry==249,"unexpected source resource/material call");
 if(entry==175){
  check(!native_execution,"native capture retained guest texture eviction");
 }else calls.push_back({3,entry,c.r[4].d[0],c.r[5].d[0]});
 c.pc=c.r[31].w[0];
}
void unit_0020(Cpu &c,unsigned entry,unsigned depth){
 if(entry==218 || entry==223){check(!native_execution,"native capture retained surface packet helper");
  c.pc=entry==218?0x182e68:0x182ff0;retail_surface(c,depth);return;
 }
 check(entry==227,"unexpected source capture call");calls.push_back({0x20,entry,c.r[4].d[0],0});c.pc=c.r[31].w[0];
}
void unit_0004(Cpu &c,unsigned entry,unsigned depth){
 check(!native_execution && entry==127,"native capture retained rectangle packet helper");c.pc=0x1119f0;retail_rectangle(c,depth);
}
void unit_008F(Cpu &c,unsigned entry,unsigned depth){
 check(!native_execution,"native capture retained graphics SDK");
 if(entry==115 || entry==118){c.pc=entry==115?0x33d6e0:0x33d8c8;retail_sdk(c,depth);}
 else if(entry==211){c.pc=0x33efc0;retail_size(c,depth);}
 else if(entry==98){c.pc=0x33d180;retail_mode(c,depth);}
 else throw std::runtime_error("unexpected SDK source helper");
}
void unit_0081(Cpu &c,unsigned entry,unsigned){
 check(entry==225 || entry==248,"unexpected source curve update");
 calls.push_back({0x81,entry,c.r[4].d[0],entry==248?c.r[5].d[0]:0});c.pc=c.r[31].w[0];
}
#include "capture_authors.inc"

void load_source(){
 std::memset(g_ram,0,kRamSize);std::memset(g_spr,0xa5,kScratchpadSize);
 const auto count=load<std::uint16_t>(source_elf.data()+44),size=load<std::uint16_t>(source_elf.data()+42);
 const auto offset=load<unsigned>(source_elf.data()+28);
 for(unsigned i=0;i<count;++i){const auto *p=source_elf.data()+offset+i*size;
  if(load<unsigned>(p)!=1)continue;
  std::memcpy(g_ram+load<unsigned>(p+8),source_elf.data()+load<unsigned>(p+4),load<unsigned>(p+16));
 }
 source_memory_revision::replace_ram(g_ram);scene_source::world_epoch.fetch_add(1);
 at1::surface_resources::reset();at1_surface_source::clear();at1_display_source::owner.reset();
 packets.clear();draws.clear();fans.clear();calls.clear();turns.clear();materials.clear();events.clear();
 screen_source::submit=submit;screen_source::submit_run=submit_run;screen_source::submit_material=material;at1::surface_resources::consumer=target;
 yields=0;should_yield=false;
}
Cpu seed(unsigned count,bool projected,int opacity,unsigned texture_index,bool pause){
 load_source();descriptor=0xadeae0+320*texture_index;
 st32(owner,0);st32(owner+4,projected?0x1600000:0);st16(owner+8,320);st16(owner+10,224);
 st32(owner+20,unsigned(opacity));st32(owner+56,curve);
 st32(owner+24,4);st32(owner+28,10);st32(owner+32,512);st32(owner+36,256);st32(owner+40,display);
 st16(owner+44,texture_index==4?0x240:0);
 if(texture_index==4)(void)at1::surface_resources::create(at1_capture_source::detail::object(owner+24),
  scene_source::world_epoch.load(),{512,256,at1::display_resources::ColorFormat::rgb8_alpha1,at1::display_resources::DepthFormat::unsigned32});
 st32(settings,count);st32(settings+4,7);st32(settings+8,texture_index);st32(settings+16,0);st32(settings+20,0);
 st32(display,kScratchpadBase);st32(display+4,kScratchpadBase);st32(display+48,0);
 st32(descriptor,0x240);st32(descriptor+4,0xffffffff);st16(descriptor+16,0);st16(descriptor+26,32);
 st64(descriptor+32,0x240u|(8ull<<14)|(10ull<<20)|(9ull<<26)|(8ull<<30)|(1ull<<34));
 for(unsigned i=0;i<=count;++i){const auto p=curve+24*i;
  st64(p,std::uint64_t((i*73+8)&16383u)|(std::uint64_t((i*101+24)&16383u)<<16));
  st32(p+8,160u+i*97u);st32(p+12,std::bit_cast<unsigned>(float(int(i%13)-6)/7.f));
  st32(p+16,std::bit_cast<unsigned>(float(int(i%11)-5)/9.f));st32(p+20,0);
 }
 Cpu c{};c.budget=pause?-1:10000000;c.pc=0x306630;
 for(unsigned i=1;i<32;++i){c.r[i].d[0]=0x12340000+i;c.r[i].d[1]=0x56780000+i;}
 set32(c.r[4],display);set32(c.r[5],owner);set32(c.r[28],0xa7ea70);set32(c.r[29],stack);set32(c.r[31],returned);
 c.vu0.vf[0].w[3]=0x3f800000;
 for(unsigned i=20;i<24;++i)for(unsigned j=0;j<4;++j)c.vu0.vf[i].w[j]=0;
 c.vu0.vf[20].f[0]=1.25f;c.vu0.vf[21].f[1]=.875f;c.vu0.vf[22].f[2]=1.f;
 c.vu0.vf[23].f[0]=2048.f;c.vu0.vf[23].f[1]=2048.f;c.vu0.vf[23].f[2]=123456.f;c.vu0.vf[23].f[3]=1.f;
 if(texture_index!=4){
  const std::array<std::uint8_t,2> pixel{};
  check(at1_tim2_transfer::publish_with(c,display,{{descriptor,0,0},1,1,10,pixel},
        [](Cpu&,unsigned,const at1_tim2_transfer::Upload &){return true;}),"source texture was not published");
 }
 should_yield=pause;return c;
}
using Author=void(*)(Cpu&,unsigned);
void execute(Author author,Cpu &c){
 native_execution=author==native_fan;
 for(unsigned tries=0;tries<8 && c.pc!=returned;++tries){author(c,0);if(c.pc&kUnwind)c.budget=10000000;}
 check(c.pc==returned && c.r[29].w[0]==stack,"source curve changed its return frame");
}
screen_source::Vertex old_vertex(const std::uint8_t *p,unsigned rgba){
 const auto uv=load<std::uint64_t>(p),xy=load<std::uint64_t>(p+8);
 screen_source::Vertex v{unsigned(xy&65535u),unsigned(xy>>16&65535u),unsigned(xy>>32),rgba,
  unsigned(uv&16383u),unsigned(uv>>16&16383u)};v.q=0;return v;
}
bool same(const screen_source::Vertex &a,const screen_source::Vertex &b){
 return a.x==b.x && a.y==b.y && a.z==b.z && a.rgba==b.rgba && a.u==b.u && a.v==b.v && a.q==b.q;
}
void compare(const std::vector<std::uint8_t> &expected,unsigned texture_index){
 unsigned actual=0;
 for(unsigned off=0;off<expected.size();){const auto *p=expected.data()+off;
  const auto count=load<std::uint64_t>(p+48)&32767u;
  check(off+64+count*16<=expected.size() && count>=2 && load<std::uint64_t>(p+16)==0x155,"retail fan oracle shape changed");
  const auto rgba=load<unsigned>(p+32);
  check(actual<fans.size(),"native fan lost an authored group");
  const auto &fan=fans[actual++];
  const auto &draw=fan.draw;
  check(fan.vertices.size()==count,"native fan changed group size");
  check(draw.textured && draw.blend && draw.fixed_uv && !draw.smooth && !draw.fog && !draw.antialias,"native fan changed style");
  check(draw.texture.tex0==(load<std::uint64_t>(p+24)&scene_source::material_texture_fields),"native fan changed sampling policy");
  if(texture_index==4)check(draw.texture.surface==at1_capture_source::detail::existing(owner+24)->color.value && draw.surface_lease,"native fan lost capture lease");
  else check(draw.texture.image==scene_source::ImageSource{descriptor,0,0},"native fan changed image owner");
  check(draw.count==3 && draw.topology==scene_source::WorldTopology::triangles && !draw.material_only,"native fan topology changed");
  for(unsigned i=0;i<count;++i) {
   const auto x=old_vertex(p+64+16*i,rgba),&y=fan.vertices[i];
   if(!same(x,y)){
    std::fprintf(stderr,"vertex %u actual=%x,%x,%x/%x,%x expected=%x,%x,%x/%x,%x\n",i,y.x,y.y,y.z,y.u,y.v,x.x,x.y,x.z,x.u,x.v);
    check(false,"native fan vertex differs from actual retail source");
   }
  }
  off+=64+unsigned(count)*16;
 }
 check(actual==fans.size() && draws.empty(),"native fan emitted work outside authored groups");
}
void fan_case(unsigned count,bool projected,int opacity,unsigned texture_index,bool pause){
 ++cases;auto c=seed(count,projected,opacity,texture_index,pause);execute(retail_fan,c);collect_packet();
 const auto expected=packets;const auto original=c;const auto original_calls=calls;
 c=seed(count,projected,opacity,texture_index,pause);execute(native_fan,c);compare(expected,texture_index);
 check(calls==original_calls,"native curve changed resource/update order");
 for(unsigned i=16;i<24;++i)check(c.r[i].d[0]==original.r[i].d[0] && c.r[i].d[1]==original.r[i].d[1],"native curve changed saved register");
 check(c.r[28].d[0]==original.r[28].d[0] && c.r[30].d[0]==original.r[30].d[0] && c.r[31].d[0]==original.r[31].d[0],"native curve changed caller state");
 check(c.fcr31==original.fcr31,"native curve changed floating flags");
 if(!pause && texture_index!=4 && count<=360){
  if(c.budget!=original.budget)std::fprintf(stderr,"budget count=%u projected=%u alpha=%d actual=%lld expected=%lld\n",count,projected,opacity,(long long)c.budget,(long long)original.budget);
  check(c.budget==original.budget,"native curve changed nominal source cost");
 }
 check(std::all_of(g_spr,g_spr+kScratchpadSize,[](auto x){return x==0xa5;}),"native curve wrote a packet");
 check(ld32(display)==kScratchpadBase && ld32(display+48)==0,"native curve retained packet accounting");
 if(pause && count>360)check(yields==1,"native curve lost its completed-group safe point");
}
Cpu surface_cpu(unsigned pc){
 Cpu c{};c.budget=1000000;c.pc=pc;
 for(unsigned i=1;i<32;++i){c.r[i].d[0]=0x12340000+i;c.r[i].d[1]=0x56780000+i;}
 set32(c.r[4],owner);set32(c.r[5],display);set32(c.r[28],0xa7ea70);
 set32(c.r[29],stack);set32(c.r[31],returned);return c;
}
void run_surface(Cpu &c,unsigned pc,bool native){
 c.pc=pc;set32(c.r[4],owner);set32(c.r[31],returned);native_execution=native;
 (native?native_surface:retail_surface)(c,0);
 check(c.pc==returned && c.r[29].w[0]==stack,"capture surface changed its return frame");
}
void source_display_environment(){
 native_execution=false;
 for(unsigned i=0;i<2;++i){const unsigned out=0xade6d0+i*368;
  std::memset(g_ram+out,0,128);auto c=surface_cpu(0x33d6e0);
  set32(c.r[4],out);set32(c.r[5],1);set32(c.r[6],640);set32(c.r[7],448);
  set32(c.r[8],2);set32(c.r[9],58);retail_sdk(c,0);
  st64(out,(ld64(out)&~511ull)|(i?0x60:0x30));
 }
}
Cpu surface_seed(unsigned width,unsigned bank,bool native){
 load_source();source_display_environment();
 st32(display,kScratchpadBase);st32(display+4,kScratchpadBase);st32(display+32,bank);st32(display+48,0);
 auto c=surface_cpu(0x182cb8);run_surface(c,0x182cb8,native);
 check(ld32(owner)==4 && ld32(owner+4)==10 && ld32(owner+8)==512 && ld32(owner+12)==256 && ld32(owner+16)==display,
       "capture initializer changed game-visible source fields");
 st32(owner+8,width);run_surface(c,0x182ce8,native);
 check(c.r[2].d[0]==0,"capture allocation changed success result");
 if(native)at1_display_source::owner.initialize(display,scene_source::world_epoch.load(),
   {640,448,at1::display_resources::ColorFormat::rgb8,at1::display_resources::DepthFormat::unsigned16},{640,448,true,false});
 return c;
}
void compare_material(const scene_source::WorldMaterial &actual,const std::uint8_t *old){
 using C=scene_source::WorldMaterialContext;using V=scene_source::WorldMaterialValues;
 const auto &a=actual.values.contexts[0];
 check(a.fields==(C::origin|C::scissor|C::color_policy|C::depth_policy|C::test),"capture material omitted target policy");
 check((a.color_value&0xffffffff3f000000ull)==(load<std::uint64_t>(old)&0xffffffff3f000000ull),"capture color policy differs from retail SDK");
 check((a.depth_value&0x10f000000ull)==(load<std::uint64_t>(old+16)&0x10f000000ull),"capture depth policy differs from retail SDK");
 check(a.origin_value==load<std::uint64_t>(old+32) && a.scissor_value==load<std::uint64_t>(old+48),"capture viewport differs from retail SDK");
 check(actual.values.fields==(V::color_clamp|V::dither) && actual.values.color_clamp_value==(load<unsigned>(old+80)&1u) &&
       actual.values.dither_value==(load<unsigned>(old+96)&1u),"capture global policy differs from retail SDK");
 check(a.test_value==load<std::uint64_t>(old+112),"capture depth test differs from retail SDK");
}
void surface_case(unsigned width,unsigned bank){
 ++cases;auto c=surface_seed(width,bank,false);const auto before=c.budget;run_surface(c,0x183100,false);collect_packet();
 const auto expected=packets;const auto original=c;const auto cost=before-c.budget;
 check(expected.size()==512,"retail capture oracle envelope changed");
 c=surface_seed(width,bank,true);const auto native_before=c.budget;run_surface(c,0x183100,true);
 check(events=="TMDTM" && turns.size()==2 && materials.size()==2 && draws.size()==1,"native capture changed publication order");
 const auto lease=at1_capture_source::detail::existing(owner);const auto &turn=turns[0];
  check(lease->spec.color==at1::display_resources::ColorFormat::rgb8_alpha1,"capture must retain full native RGB");
 check(turn.resources==lease && turn.context_mask==1 && turn.viewport==at1::display_resources::Viewport{0,0,width,256},"capture target extent or owner changed");
 check(turn.initializing,"the capture owner's first clear cannot initialize its attachments");
 check(turn.clear.enabled && turn.clear.rgba==load<unsigned>(expected.data()+192) && turn.clear.depth==load<unsigned>(expected.data()+212),"capture clear differs from source");
 check(turns[1].restore_display && !turns[1].clear.enabled && turns[1].context_mask==1,"capture did not restore display exactly once");
 compare_material(materials[0],expected.data()+16);compare_material(materials[1],expected.data()+384);
 const auto &draw=draws[0];const auto *packet=expected.data()+256;
 check(draw.topology==scene_source::WorldTopology::rectangle && draw.count==2 && draw.textured && draw.blend && draw.fixed_uv,"capture rectangle style changed");
 check(draw.texture.tex0==(load<std::uint64_t>(packet+32)&scene_source::material_texture_fields),"capture display sampler changed");
 check(draw.texture.surface==at1_display_source::owner.current()->colors[bank].value && draw.surface_lease,"capture sampled the wrong display bank");
 for(unsigned i=0;i<2;++i){const auto &v=draw.vertices[i];const auto *p=packet+48+i*32;
  check(v.rgba==0x80808080u && v.u==load<unsigned>(p) && v.v==load<unsigned>(p+4) &&
        v.x==load<unsigned>(p+16) && v.y==load<unsigned>(p+20) && v.z==load<unsigned>(p+24),"capture rectangle differs from source coordinates");
 }
 if(native_before-c.budget!=cost)std::fprintf(stderr,"capture cost width=%u bank=%u actual=%lld expected=%lld\n",width,bank,(long long)(native_before-c.budget),(long long)cost);
 check(native_before-c.budget==cost,"capture changed nominal source cost");
 for(unsigned i=16;i<24;++i)check(c.r[i].d[0]==original.r[i].d[0] && c.r[i].d[1]==original.r[i].d[1],"capture changed saved caller registers");
 check(at1_surface_source::selection().offscreen==lease,"capture did not select its own completed texture");
 check(std::all_of(g_spr,g_spr+kScratchpadSize,[](auto x){return x==0xa5;}),"native capture wrote packet storage");
 check(ld32(display)==kScratchpadBase && ld32(display+48)==0,"native capture retained packet accounting");
 // Slot 4 is a selected capture lease; its former image/CLUT
 // pointers must not be interpreted as guest pixel storage.
 const auto slot=at1_texture_manager::indexed_descriptor(4);
 st32(slot+96,~0u);st32(slot+100,~0u);
 check(at1_texture_manager::image_ready(slot) && at1_texture_manager::palette_ready(slot),
       "capture slot was treated as an unpublished RAM texture");
 at1_texture_manager::ensure(c,slot,false,0);
 at1_texture_manager::ensure(c,slot,true,0);
 check(!at1_tim2_transfer::published({slot,0,0}) &&
       !at1_tim2_transfer::published({slot,1,0}),
       "capture slot published a fake TIM resource");
 screen_source::Draw sampled;at1_capture_source::texture(sampled);
 check(sampled.texture.surface==lease->color.value && ((sampled.texture.tex0>>26)&15u)==unsigned(std::countr_zero(width)),"capture sampling ignored source extent");
 run_surface(c,0x182e10,true);check(!at1_capture_source::allocated(owner) && !at1_surface_source::selected.surface,"capture retirement retained owner selection");
 bool refused=false;try{(void)at1_texture_manager::image_ready(slot);}catch(const std::runtime_error&){refused=true;}
 check(refused,"retired capture slot would fall back to a RAM image upload");
 check(turn.resources==lease && sampled.surface_lease && lease->spec.width==width,"queued capture lost its immutable lifetime");
 run_surface(c,0x182ce8,true);check(at1_capture_source::detail::existing(owner)->color!=lease->color,"capture reallocation reused a queued identity");
}
void scratch_alias_case(){
 ++cases;
 auto c=seed(1,true,64,4,false);
 constexpr unsigned project_w=0xa79a08;
 set32(c.r[29],project_w-24);
 st32(project_w,0x3f800000);
 (void)at1_capture_source::detail::curve_point(c,curve,settings,owner,true,0x80808080);
 check(ld32(project_w)==0 && ld32(project_w+4)==0 && c.vu0.vf[4].w[3]==0,
       "projection read the old value of its aliased guest scratch");
}
void rejection_cases(){
 ++cases;auto c=surface_seed(512,0,true);st8(0x182e68,ld8(0x182e68)^1u);
 bool rejected=false;try{run_surface(c,0x183100,true);}catch(const std::runtime_error&){rejected=true;}
 check(rejected && events.empty(),"mutated capture source published work");
 ++cases;c=surface_seed(512,0,true);st32(owner+8,256);rejected=false;
 try{run_surface(c,0x183100,true);}catch(const std::runtime_error&){rejected=true;}
 check(rejected && events.empty(),"capture silently reused mismatched extent");
 ++cases;c=surface_seed(512,0,true);screen_source::submit=nullptr;rejected=false;
 try{run_surface(c,0x183100,true);}catch(const std::runtime_error&){rejected=true;}
 check(rejected && draws.empty() && std::all_of(g_spr,g_spr+kScratchpadSize,[](auto x){return x==0xa5;}),"missing native sink replayed a capture packet");
}
}
int main(int argc,char **argv){
 try{check(argc==2,"retail ELF required");std::ifstream in(argv[1],std::ios::binary);source_elf.assign(std::istreambuf_iterator<char>(in),{});
  for(bool projected:{false,true})for(unsigned count:{0u,1u,3u,360u,361u,722u})for(int opacity:{-1,0,64,200})
   for(unsigned texture:{4u,25u})fan_case(count,projected,opacity,texture,false);
  for(bool projected:{false,true})fan_case(722,projected,64,4,true);
  for(unsigned width:{256u,512u})for(unsigned bank:{0u,1u})surface_case(width,bank);
  scratch_alias_case();rejection_cases();
  std::printf("NATIVE_CAPTURE_SOURCE PASS cases=%u checks=%u geometry=actual_retail_fans scratch_writes=0\n",cases,checks);
 }catch(const std::exception &error){std::fprintf(stderr,"capture failure: %s\n",error.what());return 1;}
}
