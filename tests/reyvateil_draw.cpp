#include "ps2/cpu.hpp"
#include "ps2/memory.hpp"
#include "ps2/mmi.hpp"
#include "ps2/fpu.hpp"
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

// Child render/stat endpoints are captured, not actual packets or actor data.
static constexpr unsigned O=0x1200000,SP=O-48,CTX=0x1100000;
static std::vector<unsigned> calls;
static unsigned expected_actor=0;
static void done(Cpu&c){c.pc=c.r[31].w[0];}
static void draw_call(Cpu&c,unsigned pc,unsigned object){
 assert(c.r[4].w[0]==CTX&&c.r[5].w[0]==object);calls.push_back(pc);done(c);
}
void unit_000D(Cpu&c,unsigned e,unsigned){assert(e==91&&c.r[4].w[0]==CTX&&c.r[31].w[0]==0x2d494c);assert(c.r[29].w[0]==SP-64);calls.push_back(0x134c34);done(c);}
void unit_006F(Cpu&c,unsigned e,unsigned){
 if(e==469)draw_call(c,0x2bfb44,O+1036);
 else{assert(e==276&&(c.r[5].w[0]==O+1452||c.r[5].w[0]==O+2532));draw_call(c,0x2bec78,c.r[5].w[0]);}
}
void unit_0071(Cpu&c,unsigned e,unsigned){assert(e==21||e==213);draw_call(c,e==21?0x2c4178:0x2c5570,O+(e==21?4172:1344));}
void unit_0007(Cpu&c,unsigned e,unsigned){assert(e==106);auto o=c.r[5].w[0];assert(o==O+3660||o==O+3760||o==O+3860||o==O+4376);draw_call(c,0x11e3d4,o);}
void unit_0022(Cpu&c,unsigned e,unsigned){assert(e==374&&c.r[4].w[0]==expected_actor);calls.push_back(0x18b2b0);c.f[0]=0x3f800000;done(c);}
void unit_0010(Cpu&c,unsigned e,unsigned){assert(e==239);draw_call(c,0x142730,O+4480);}
void unit_0075(Cpu&c,unsigned e,unsigned){
 if(e==54||e==57){assert(c.r[4].w[0]==O&&c.r[5].w[0]==SP-64&&c.r[6].w[0]==SP-60);st32(c.r[5].w[0],e);st32(c.r[6].w[0],e+1);calls.push_back(e==54?0x2d4488:0x2d45ac);}
 else if(e==60){assert(c.r[4].w[0]==O);c.r[2].w[0]=7;calls.push_back(0x2d46d0);}
 else if(e==210){assert(c.r[4].w[0]==ld32(O+7076)&&c.r[5].w[0]==ld32(O+7136)-1);c.r[2].w[0]=19;calls.push_back(0x2d5ac8);}
 else{assert(e==222);draw_call(c,0x2d5c1c,O+3960);return;}
 done(c);
}
/* ORIGINAL_FUNCTIONS */
int main(){
 const std::vector<unsigned> full={0x134c34,0x2bfb44,0x2c4178,0x2c5570,0x2d4488,0x2d45ac,0x2d46d0,0x11e3d4,0x18b2b0,0x11e3d4,0x2d5ac8,0x11e3d4,0x2d5c1c,0x11e3d4,0x2bec78,0x2bec78,0x142730};
 unsigned cases=0;
 for(unsigned stage=0;stage<6;++stage)for(unsigned held:{0u,0x8000u,0xffffu})for(unsigned row=0;row<3;++row)for(unsigned level:{0u,5u,10u}){
  // Synthetic writable template buffers, not extracted game assets.
  st32(O+3660,0x1400000);st32(O+3760,0x1401000);st32(O+3860,0x1402000);
  std::fill(g_ram+0x1400000,g_ram+0x1403000,0x5a);
  st16(O+2,stage);st32(0xadea28,held);st32(O+7076,row);st32(O+7136,level);st32(0xa3acf4,0x3f800000);
  expected_actor=row==0?1:row==1?2:7;calls.clear();Cpu c{};c.budget=1000000;c.r[4].w[0]=CTX;c.r[5].w[0]=O;c.r[29].w[0]=SP;c.r[31].w[0]=0x13cd50;
  for(unsigned r=16;r<=19;++r)c.r[r].d[0]=0x1234567800000000ull+r;
  reyv_draw(c,0,0);assert(c.pc==0x13cd50&&c.r[29].w[0]==SP);
  for(unsigned r=16;r<=19;++r)assert(c.r[r].d[0]==0x1234567800000000ull+r);
  bool hidden=(stage==3||stage==5)&&(held&0x8000);
  assert(calls==(hidden?std::vector<unsigned>{0x134c34}:full));
  if(hidden)assert(ld32(0x1400000+544)==0x5a5a5a5a);
  else{assert(ld32(0x1400000+544)==54&&ld32(0x1400000+1072)==58);assert(ld16(0x1400000+248)==(level==10?0xffff:level));assert(ld16(0x1402000+56)==std::uint16_t(level-1));}
  ++cases;
 }
 std::cout<<"Reyvateil draw PASS: "<<cases<<" stage/held/row/level cases\n";
}
