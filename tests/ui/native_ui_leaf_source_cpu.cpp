#include "at1_ui_leaf_source.hpp"
#include "native_image_source_fixture.hpp"
#include "ps2/generated.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <vector>
#include "../fixtures/ee_ram_only.hpp"
namespace ps2 {
void breakpoint(Cpu&,unsigned){throw std::runtime_error("unexpected breakpoint");}
bool preempt(Cpu&){throw std::runtime_error("unexpected internal preemption");}

}
using namespace ps2;
namespace {
constexpr unsigned sprite=0x1400000,context=0x1500000,stack=0x1e00000,returned=0x12345678;
unsigned selected=25,descriptor=0xadeae0+25*320;
unsigned checks{},cases{};bool native_execution{},defer{},suspended{},cold_linear_palette{};
unsigned old_cursor{},old_count{};
void check(bool value,const char *why){++checks;if(!value)throw std::runtime_error(why);}
std::vector<std::uint8_t> source_elf;
std::vector<screen_source::Draw> draws;
struct Call {unsigned unit,entry;std::uint64_t a,b,c,d,ra;bool operator==(const Call&) const=default;};
std::vector<Call> calls;
bool submit(Cpu&,const screen_source::Draw &draw){
 check(ld32(context)==old_cursor && ld32(context+48)==old_count,"native UI leaf retained packet accounting");
 draws.push_back(draw);return true;
}
void unit_0001(Cpu &c,unsigned entry,unsigned){
 check(!native_execution && entry==259,"native UI leaf retained packet flush");
 st32(context,kScratchpadBase+8192);st32(context+48,0);c.pc=c.r[31].w[0];
}
void unit_0003(Cpu &c,unsigned entry,unsigned){
 check(entry==92 || entry==108 || entry==175 || entry==205,"unexpected UI source resource call");
 check(!(native_execution && selected-2u<3u && entry!=205),"captured UI leaf requested image residency");
 calls.push_back({3,entry,c.r[4].d[0],c.r[5].d[0],c.r[6].d[0],c.r[7].d[0],c.r[31].d[0]});
 check(!native_execution || entry!=175,"native UI leaf retained placement touch");
 if(entry==92){
  if(cold_linear_palette){
   st16(descriptor+10,2);st16(descriptor+16,6);st16(descriptor+304,0);
   st64(descriptor+32,0x900005dd400000ull);
  }
  if(native_execution)native_image_fixture::complete(0x10cbd4,descriptor);else st32(descriptor,0x240);
 }
 if(entry==108){
  if(native_execution && cold_linear_palette){
   constexpr std::array<std::uint8_t,16*6*2> pixels{};
   native_image_fixture::publish({{descriptor,1,0},16,6,2,pixels});
  }else if(native_execution)native_image_fixture::complete(0x10cd80,descriptor);
  else st32(descriptor+4,0x270);
  st16(descriptor+306,ld16(descriptor+304));
 }
 c.pc=c.r[31].w[0];
 if((entry==108 || (selected-2u<3u && entry==205)) && defer && !suspended){suspended=true;c.pc=entry==205?0x10e02c:0x10cd80;}
}
void unit_0004(Cpu &c,unsigned entry,unsigned){
 check(entry==290,"unexpected UI source palette selector");
 check(!(native_execution && selected-2u<3u),"captured UI leaf requested palette selection");
 calls.push_back({4,entry,c.r[4].d[0],c.r[5].d[0],c.r[6].d[0],c.r[7].d[0],c.r[31].d[0]});
 st16(descriptor+304,3);c.pc=c.r[31].w[0];
}
#include "ui_leaf_authors.inc"
using Author=void(*)(Cpu&,unsigned);
constexpr std::array originals{retail_0,retail_1,retail_2},native{native_0,native_1,native_2};
Cpu seed(unsigned kind,unsigned variant,int fog,int color,bool empty,bool negative,unsigned index=25){
 selected=index;descriptor=0xadeae0+index*320;
 std::memset(g_ram,0,kRamSize);std::memset(g_spr,0xa5,kScratchpadSize);
 const auto count=load<std::uint16_t>(source_elf.data()+44),size=load<std::uint16_t>(source_elf.data()+42);
 const auto offset=load<unsigned>(source_elf.data()+28);
 for(unsigned i=0;i<count;++i){const auto *p=source_elf.data()+offset+i*size;
  if(load<unsigned>(p)==1)std::memcpy(g_ram+load<unsigned>(p+8),source_elf.data()+load<unsigned>(p+4),load<unsigned>(p+16));
 }
 source_memory_revision::replace_ram(g_ram);draws.clear();calls.clear();screen_source::submit=submit;
 st32(context,kScratchpadBase+(variant==3?507*16:0));st32(context+48,variant==3?507:0);
 old_cursor=ld32(context);old_count=ld32(context+48);
 st16(sprite,index);st16(sprite+2,std::uint16_t(negative?-7:3));st16(sprite+4,std::uint16_t(negative?-11:5));
 st16(sprite+6,10);st16(sprite+8,12);st16(sprite+10,empty?0:8);st16(sprite+12,9);
 st32(descriptor,variant==1?~0u:0x240);st32(descriptor+4,variant==1?~0u:0x270);
 st16(descriptor+16,variant==2?0:variant==1?4:1);st16(descriptor+26,7);st16(descriptor+304,1);st16(descriptor+306,1);
 st64(descriptor+32,0x123|(1ull<<14)|((variant==2?0ull:0x13ull)<<20)|(5ull<<26)|(6ull<<30)|(1ull<<34)|(0x700ull<<37)|(1ull<<55));
 st32(0xc26534,12);st64(0xa7a778,0x3f12345680402010ull);st32(0xa7a798,0x92345678);
 for(unsigned i=0;i<4;++i)st32(0xc265d0+4*i,16u<<i);
 Cpu c{};c.budget=1000000;c.pc=std::array{0x114a90u,0x114f94u,0x11538cu}[kind];
 for(unsigned i=1;i<32;++i){c.r[i].d[0]=0x12340000+i;c.r[i].d[1]=0x56780000+i;}
 set32(c.r[4],context);set32(c.r[5],sprite);set32(c.r[28],0xa7ea70);set32(c.r[29],stack);set32(c.r[31],returned);
 set32(c.r[6],kind?unsigned(fog):negative?unsigned(-12):0x6d20);
 set32(c.r[7],kind?unsigned(color):negative?unsigned(-19):0x7330);
 set32(c.r[8],kind?(negative?unsigned(-12):0x6d20):8*16);
 set32(c.r[9],kind?(negative?unsigned(-19):0x7330):9*16);set32(c.r[10],0x92345678);
 set32(c.r[11],empty?0:8*16);st32(stack,9*16);defer=variant==1;suspended=false;cold_linear_palette=false;return c;
}
void execute(Cpu &c,unsigned kind,bool use_native){
 native_execution=use_native;if(use_native && selected-2u>=3u)native_image_fixture::seed(descriptor);
 const auto run=use_native?native[kind]:originals[kind];run(c,0);
 if(c.pc==0x10cd80 || c.pc==0x10e02c){check(draws.empty() && suspended,"UI leaf published before resource callback completed");c.pc=c.r[31].w[0];run(c,0);}
 check(c.pc==returned && c.r[29].w[0]==stack,"UI leaf changed return frame");
}
void geometry(unsigned kind,const std::vector<std::uint8_t> &packet){
 if(packet.empty()){check(draws.empty(),"empty UI source emitted geometry");return;}
 check(draws.size()==1,"UI leaf native draw count changed");const auto &draw=draws[0];
 const auto *p=packet.data();const auto prim=kind?unsigned(load<std::uint64_t>(p)>>47&2047u):unsigned(load<std::uint64_t>(p+16));
 check(draw.count==(kind?4u:2u) && draw.topology==(kind?scene_source::WorldTopology::strip:scene_source::WorldTopology::rectangle),"UI leaf changed source topology");
 check(draw.context==0 && draw.textured==bool(prim&16) && draw.fog==bool(prim&32) && draw.blend==bool(prim&64) &&
       draw.smooth==bool(prim&8) && draw.fixed_uv==bool(prim&256),"UI leaf changed source style");
 check(draw.texture.tex0==(load<std::uint64_t>(p+(kind?16:24))&scene_source::material_texture_fields),"UI leaf sampler changed");
 if(selected-2u<3u)check(draw.texture.surface && draw.surface_lease && !draw.texture.image && !draw.texture.palette,"captured UI leaf lost its owner");
 else {
  check(draw.texture.image==at1_texture_manager::image_source(descriptor),"UI leaf changed image owner");
  check(draw.texture.palette==at1_texture_manager::palette_source(descriptor,ld64(descriptor+32)),"UI leaf changed palette owner");
 }
 for(unsigned i=0;i<draw.count;++i){const auto &v=draw.vertices[i];
  if(kind){const auto *uv=p+48+32*i,*xy=uv+16;unsigned rgba=0;for(unsigned j=0;j<4;++j)rgba|=(load<unsigned>(p+32+4*j)&255)<<(8*j);
   check(v.x==(load<unsigned>(xy)&65535u) && v.y==(load<unsigned>(xy+4)&65535u) && v.z==((load<unsigned>(xy+8)>>4)&0xffffffu),"UI fog position or depth changed");
   check(v.u==(load<unsigned>(uv)&16383u) && v.v==(load<unsigned>(uv+4)&16383u),"UI fog UV changed");
   check(v.rgba==rgba && v.q==1.f && v.fog==((load<unsigned>(xy+12)>>4)&255u),"UI fog color or fog value changed");
   check(draw.material_only==bool(load<unsigned>(xy+12)&0x8000u),"UI fog source suppression changed");
  }else{const auto uv=load<std::uint64_t>(p+40+16*i),xy=load<std::uint64_t>(p+48+16*i),color=load<std::uint64_t>(p+32);
   check(v.x==(xy&65535u) && v.y==(xy>>16&65535u) && v.z==unsigned(xy>>32),"UI clipped position changed");
   check(v.u==(uv&16383u) && v.v==(uv>>16&16383u) && v.rgba==unsigned(color) && std::bit_cast<unsigned>(v.q)==unsigned(color>>32),"UI clipped UV or RGBAQ changed");
  }
 }
}
void scenario(unsigned kind,unsigned variant,int fog,int color,bool empty,bool negative){
 ++cases;auto c=seed(kind,variant,fog,color,empty,negative);execute(c,kind,false);const auto original=c;auto old_calls=calls;
 std::erase_if(old_calls,[](const auto &call){return call.unit==3 && call.entry==175;});
 std::vector<std::uint8_t> expected;
 if(!kind || !empty){const unsigned bytes=kind?176:80;const auto end=ld32(context)-kScratchpadBase;check(end<=kScratchpadSize && end>=bytes,"retail UI source exceeded bank");expected.assign(g_spr+end-bytes,g_spr+end);}
 c=seed(kind,variant,fog,color,empty,negative);execute(c,kind,true);geometry(kind,expected);
 check(calls==old_calls,"UI leaf changed publication/tint callback order or arguments");
 for(unsigned i=16;i<24;++i)check(c.r[i].d[0]==original.r[i].d[0] && c.r[i].d[1]==original.r[i].d[1],"UI leaf changed saved caller register");
 check(c.r[28].d[0]==original.r[28].d[0] && c.r[30].d[0]==original.r[30].d[0] && c.r[31].d[0]==original.r[31].d[0],"UI leaf changed caller state");
 check(c.fcr31==original.fcr31,"UI leaf changed floating flags");
 if(variant!=3)check(c.budget==original.budget,"UI leaf changed nominal source cost");
 check(std::all_of(g_spr,g_spr+kScratchpadSize,[](auto x){return x==0xa5;}),"native UI leaf wrote a packet");
}
void cold_palettes(){
 for(unsigned kind=0;kind<3;++kind)for(unsigned row:{0u,5u}){
  ++cases;auto c=seed(kind,1,96,0,false,false);cold_linear_palette=true;
  st16(descriptor+16,0);st16(sprite+14,0x0100u|row);st32(0xc26534,7);
  execute(c,kind,true);
  check(draws.size()==1 && draws.front().texture.palette.image==scene_source::ImageSource{descriptor,1,0} &&
        draws.front().texture.palette.row==row && ld32(0xc26534)==7,"cold clipped/fog sprite inherited another atlas row");
  check(std::none_of(calls.begin(),calls.end(),[](auto &call){return call.unit==4 && call.entry==290;}),
        "cold leaf fixture must bypass the original selector");
 }
}
void rejects(){
 for(unsigned kind=0;kind<3;++kind){++cases;auto c=seed(kind,0,96,0,false,false);st8(c.pc,ld8(c.pc)^1u);bool rejected=false;
  try{execute(c,kind,true);}catch(const std::runtime_error&){rejected=true;}
  check(rejected && draws.empty(),"mutated UI source reached native sink");
 }
 ++cases;auto c=seed(1,0,96,0,false,false);st64(0x9680a8,ld64(0x9680a8)^1u);bool rejected=false;
 try{execute(c,1,true);}catch(const std::runtime_error&){rejected=true;}check(rejected && draws.empty(),"mutated UI source style reached native sink");
 ++cases;c=seed(2,0,96,0,false,false);screen_source::submit=nullptr;rejected=false;
 try{execute(c,2,true);}catch(const std::runtime_error&){rejected=true;}check(rejected && std::all_of(g_spr,g_spr+kScratchpadSize,[](auto x){return x==0xa5;}),"missing UI sink replayed a packet");
}
void captured(){
 for(unsigned index:{2u,3u,4u})for(unsigned width:{256u,512u})for(unsigned kind=0;kind<3;++kind)for(bool negative:{false,true}) {
  ++cases;
  const auto offscreen=at1::surface_resources::create(0xcafe,scene_source::world_epoch.load(),
   {width,256,at1::display_resources::ColorFormat::rgba8,at1::display_resources::DepthFormat::unsigned16});
  if(index!=4) {
   at1_display_source::owner.initialize(context,scene_source::world_epoch.load(),{width,256},{width,256,true,false});
   at1_display_source::owner.bind_texture_color(index-2,index-2);
  }
  const std::shared_ptr<const void> lease=index==4?std::static_pointer_cast<const void>(offscreen):
   std::static_pointer_cast<const void>(at1_display_source::owner.current());
  const auto surface=index==4?offscreen->color.value:at1_display_source::owner.current()->colors[index-2].value;
  const auto initialize=[&](bool native) {
   auto c=seed(kind,2,96,1000255127,false,negative,index);defer=true;
   st64(descriptor+32,(std::uint64_t(std::countr_zero(width))<<26)|(8ull<<30)|(1ull<<34));
   if(index==4)at1_surface_source::select_texture(offscreen);
   if(native) {
    const auto sampler=ld64(descriptor+32);
    if(descriptor>kRamSize-at1_texture_manager::stride)throw std::runtime_error("surface fixture descriptor range");
    std::memset(g_ram+descriptor,0xa5,at1_texture_manager::stride);
    if(index!=4)st64(descriptor+32,sampler);
   }
   return c;
  };
  auto c=initialize(false);execute(c,kind,false);const auto original=c;auto old_calls=calls;
  const unsigned bytes=kind?176:80;const auto end=ld32(context)-kScratchpadBase;
  check(end<=kScratchpadSize && end>=bytes,"captured retail leaf exceeded bank");
  const std::vector<std::uint8_t> expected(g_spr+end-bytes,g_spr+end);
  c=initialize(true);execute(c,kind,true);geometry(kind,expected);
  std::erase_if(old_calls,[](const auto &call){return call.unit==4 || (call.unit==3 && call.entry!=205);});
  check(calls==old_calls,"captured UI leaf lost tint callback or continuation");
  check(c.budget==original.budget,"captured UI leaf changed nominal source cost");
  check(c.r[29].w[0]==stack && c.r[31].w[0]==returned,"captured UI leaf changed caller frame");
  check(std::all_of(g_spr,g_spr+kScratchpadSize,[](auto x){return x==0xa5;}),"captured UI leaf wrote a packet");
  check(draws[0].surface_lease==lease && draws[0].texture.surface==surface,"captured UI leaf substituted its lease");
  at1_surface_source::clear();at1::surface_resources::reset();at1_display_source::owner.reset();geometry(kind,expected);
 }
}
}
int main(int argc,char **argv){
 try{check(argc==2,"retail ELF required");std::ifstream in(argv[1],std::ios::binary);source_elf.assign(std::istreambuf_iterator<char>(in),{});
  for(unsigned kind=0;kind<3;++kind)for(unsigned variant=0;variant<4;++variant)for(bool negative:{false,true})
   for(int fog:{0,96,255,2048})for(int color:{0,1000255127})scenario(kind,variant,fog,color,false,negative);
  for(unsigned kind=1;kind<3;++kind)scenario(kind,1,96,0,true,false);
  cold_palettes();captured();rejects();std::printf("NATIVE_UI_LEAF_SOURCE PASS cases=%u checks=%u authors=114A90,114F94,11538C scratch_writes=0\n",cases,checks);
 }catch(const std::exception &error){std::fprintf(stderr,"UI leaf failure: %s\n",error.what());return 1;}
}
