#include "ps2/cpu.hpp"
#include "ps2/memory.hpp"
#include "ps2/mmi.hpp"
#include <algorithm>
#include <array>
#include <cassert>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on=false;std::uint32_t g_watch_base=0,g_watch_end=0;
void watch_hit(std::uint32_t,std::uint32_t,const char*){throw std::runtime_error("watch");}
std::uint8_t slow_ld8(std::uint32_t){throw std::runtime_error("slow8");}
std::uint16_t slow_ld16(std::uint32_t){throw std::runtime_error("slow16");}
std::uint32_t slow_ld32(std::uint32_t){throw std::runtime_error("slow32");}
std::uint64_t slow_ld64(std::uint32_t){throw std::runtime_error("slow64");}
void slow_st8(std::uint32_t,std::uint8_t){throw std::runtime_error("store8");}
void slow_st16(std::uint32_t,std::uint16_t){throw std::runtime_error("store16");}
void slow_st32(std::uint32_t,std::uint32_t){throw std::runtime_error("store32");}
void slow_st64(std::uint32_t,std::uint64_t){throw std::runtime_error("store64");}
bool preempt(Cpu&){throw std::runtime_error("budget");}
constexpr unsigned kMaxDepth=192;
}
using namespace ps2;
static void set32(Reg128& r,std::uint32_t v){r.sd[0]=static_cast<std::int32_t>(v);}
static std::vector<int> resources;static std::vector<unsigned> draws;
static constexpr unsigned O=0x1200000,TABLE=0x896b70,FLAGS=0xc3f823,SP=0x1e00000;
void unit_000C(Cpu&c,unsigned e,unsigned){assert(e==327);resources.push_back(c.r[4].sw[0]);c.pc=c.r[31].w[0];}
void unit_0010(Cpu&c,unsigned e,unsigned){assert(e==213||e==270||e==239);if(e==270){assert(c.r[5].w[0]==7&&c.r[7].w[0]==1);assert(c.r[6].w[0]==ld32(O+4140));assert(c.r[8].w[0]==O+3328);}if(e==239)draws.push_back(0x142730);c.pc=c.r[31].w[0];}
void unit_0004(Cpu&c,unsigned e,unsigned){assert(e==264);draws.push_back(0x11399c);c.pc=c.r[31].w[0];}
void unit_000D(Cpu&c,unsigned e,unsigned){assert(e==91);draws.push_back(0x134c34);c.pc=c.r[31].w[0];}
void unit_0007(Cpu&c,unsigned e,unsigned){assert(e==106);draws.push_back(0x11e3d4);c.pc=c.r[31].w[0];}
void unit_0071(Cpu&c,unsigned e,unsigned){assert(e==213);draws.push_back(0x2c5570);c.pc=c.r[31].w[0];}
/* ORIGINAL_FUNCTIONS */
static Cpu cpu(){Cpu c{};c.budget=1000000;c.r[4].w[0]=O;c.r[29].w[0]=SP;c.r[31].w[0]=0x765432;return c;}
int main(int argc,char**argv){
 assert(argc==2);std::ifstream f(argv[1],std::ios::binary);f.read(reinterpret_cast<char*>(g_ram+TABLE),60*12);assert(f.gcount()==60*12);
 unsigned cases=0,overlays=0;
 for(int pattern=-3;pattern<60;++pattern){
  std::array<std::uint8_t,60> flags{};std::vector<unsigned> rows;
  for(unsigned i=0;i<60;++i){flags[i]=(pattern==-2||pattern==-1&&i%3==0||pattern==int(i))?255:0;st8(FLAGS+i,flags[i]);if(static_cast<std::int16_t>(ld16(TABLE+12*i+6))==1||flags[i])rows.push_back(i);}
  assert(rows.size()>=2&&rows.size()<=60);
  resources.clear();auto c=cpu();gallery_map(c,0,0);
  assert(ld32(O+4140)==rows.size()&&ld32(O+4016)==0);
  assert(resources==std::vector<int>{static_cast<std::int16_t>(ld16(TABLE+12*rows[0]+4))});
  for(unsigned i=0;i<rows.size();++i){assert(ld16(O+4020+2*i)==rows[i]);assert(ld16(O+3328+8*i)==0&&ld16(O+3330+8*i)==3);assert(ld32(O+3332+8*i)==ld32(TABLE+12*rows[i]));}
  for(unsigned row=0;row<rows.size();++row)for(unsigned edge:{0u,32u,128u,1024u,2048u,16384u,8192u,32768u}){
   st32(O+4016,row);st32(0xadea30,edge);st16(0xadea42,0);st16(0xadea46,0);resources.clear();c=cpu();gallery_update(c,0,0);
   unsigned expected=row;if(edge==32)expected=(row+1)%rows.size();if(edge==128)expected=(row+rows.size()-1)%rows.size();if(edge==1024)expected=0;if(edge==2048)expected=rows.size()-1;
   assert(ld32(O+4016)==expected);assert(c.pc==0x765432&&c.r[29].w[0]==SP&&c.r[2].sw[0]==(edge==16384?1:-1));
   const bool load=edge==32||edge==128||edge==1024||edge==2048;
   assert(resources.size()==unsigned(load));if(load)assert(resources[0]==static_cast<std::int16_t>(ld16(TABLE+12*rows[expected]+4)));
   assert(std::equal(flags.begin(),flags.end(),g_ram+FLAGS));++cases;
  }
  for(unsigned row:{0u,unsigned(rows.size()/2),unsigned(rows.size()-1)})for(unsigned repeat:{0u,14u,15u,16u,17u,20u})for(bool right:{false,true}){
   st32(O+4016,row);st32(0xadea30,0);st16(0xadea42,right?repeat:0);st16(0xadea46,right?0:repeat);resources.clear();c=cpu();gallery_update(c,0,0);
   unsigned expected=row;const bool active=repeat>=15&&!(repeat&5);if(active&&right&&row+1<rows.size())++expected;if(active&&!right&&row)--expected;
   assert(ld32(O+4016)==expected);assert(resources.size()==unsigned(expected!=row));if(expected!=row)assert(resources[0]==static_cast<std::int16_t>(ld16(TABLE+12*rows[expected]+4)));++cases;
  }
  st32(O+4016,0);st32(O+3916,O+0x10000);
  for(bool hidden:{false,true}){
   st32(O+0x10000+72,0xdeadbeef);st32(0xadea28,hidden?32768:0);draws.clear();c=cpu();c.r[4].w[0]=0x1100000;c.r[5].w[0]=O;gallery_draw(c,0,0);
   const std::vector<unsigned> visible{0x11399c,0x134c34,0x11e3d4,0x2c5570,0x142730},image{0x11399c,0x134c34};
   assert(draws==(hidden?image:visible));assert(ld32(O+0x10000+72)==(hidden?0xdeadbeefu:ld32(TABLE+12*rows[0])));assert(c.pc==0x765432&&c.r[29].w[0]==SP);++overlays;
  }
 }
 std::cout<<"Gallery source PASS: "<<cases<<" navigation, "<<overlays<<" overlay cases\n";
}
