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

static constexpr unsigned O=0x1200000,SP=0x1e00000,T=0x1300000;
static std::vector<unsigned> fades;
static unsigned hidden=0,actor_mode=99,actor_enabled=99,actor_id=99,heading=0,label=0,portrait=0,requests=0,closed=0,detail_actor=99;
static int list_result=-1;
static void done(Cpu&c){c.pc=c.r[31].w[0];}
void unit_0007(Cpu&c,unsigned e,unsigned){assert(e==116||e==117);fades.push_back(c.r[4].w[0]-O);done(c);}
void unit_0075(Cpu&c,unsigned e,unsigned){assert(c.r[4].w[0]==O+3960);if(e==247)++hidden;else{assert(e==218);detail_actor=c.r[5].w[0];}done(c);}
void unit_0071(Cpu&c,unsigned e,unsigned){if(e==29){assert(c.r[4].w[0]==O+4172);actor_mode=c.r[5].w[0];actor_enabled=c.r[6].w[0];}else if(e==14){assert(c.r[4].w[0]==O+4172);actor_id=c.r[5].w[0];}else{assert(e==211&&c.r[4].w[0]==O+1344);label=c.r[5].w[0];}done(c);}
void unit_006F(Cpu&c,unsigned e,unsigned){assert(c.r[4].w[0]==O+1036&&(e==476||e==487));++heading;done(c);}
void unit_0010(Cpu&c,unsigned e,unsigned){assert(c.r[4].w[0]==O+4480);if(e==221)c.r[2].sd[0]=list_result;else{assert(e==260);++closed;}done(c);}
void unit_000C(Cpu&c,unsigned e,unsigned){assert(e==327);portrait=c.r[4].w[0];++requests;done(c);}
void unit_0022(Cpu&c,unsigned e,unsigned){if(e==79)c.r[2].sd[0]=c.r[4].w[0]+1000;else if(e==80)c.r[2].sd[0]=c.r[4].w[0]+2000;else{assert(e==90);c.r[2].sd[0]=c.r[4].w[0]+3000;}done(c);}
/* ORIGINAL_FUNCTIONS */
static Cpu cpu(){Cpu c{};c.budget=1000000;c.r[4].w[0]=O;c.r[29].w[0]=SP;c.r[31].w[0]=0x765432;return c;}
int main(){unsigned cases=0;
 for(unsigned actor=0;actor<3;++actor){st32(O+7076,actor);heading=0;detail_actor=actor_id=label=99;auto c=cpu();stage4_initialize(c,0,0);assert(c.pc==0x765432&&c.r[29].w[0]==SP);assert(detail_actor==actor&&actor_id==(actor==0?1u:actor==1?2u:7u)&&actor_mode==0&&actor_enabled==1&&label==0xa3ae10&&heading==2);}
 for(unsigned stage:{2u,4u})for(unsigned mask=0;mask<65536;++mask){
  st64(O,stage|(std::uint64_t(stage)<<16));st32(0xadea30,mask);fades.clear();hidden=0;actor_mode=actor_enabled=99;auto c=cpu();if(stage==2)stage2_update(c,0,0);else stage4_update(c,0,0);
  const bool cancel=mask&16384,change=stage==2&&!cancel&&(mask&4096);assert(c.pc==0x765432&&c.r[29].w[0]==SP&&c.r[2].sw[0]==(cancel?1:-1));assert(ld16(O)==(change?3:stage)&&ld16(O+2)==stage&&bool(ld32(O+4)&1)==change);
  assert(hidden==(cancel||change?1u:0u));assert(actor_mode==(cancel?1u:99u)&&actor_enabled==(cancel?0u:99u));
  if(stage==2&&cancel)assert((fades==std::vector<unsigned>{3860}));else if(change)assert((fades==std::vector<unsigned>{3760,3860}));else assert(fades.empty());++cases;
 }
 constexpr unsigned ids[]={5,17,50,76};st32(O+4376,T);for(unsigned row=0;row<4;++row)st32(O+7032+row*4,ids[row]);
 for(unsigned row=0;row<4;++row)for(int result:{-1,0,1,2,3,5})for(bool same:{false,true}){
  st16(O+5568,row);st32(0xc3ee20,same?67+ids[row]:999);st32(0xc3ee28,128);st32(0xc3ee2c,0);list_result=result;requests=closed=0;fades.clear();auto c=cpu();stage5_update(c,0,0);
  assert(c.pc==0x765432&&c.r[29].w[0]==SP&&c.r[2].sw[0]==(result==2?1:-1));assert(requests==(same?0u:1u));if(!same)assert(portrait==67+ids[row]&&ld32(0xc3ee28)==0&&ld32(0xc3ee2c)==4);else assert(ld32(0xc3ee28)==128);
  assert(ld32(T+120)==ids[row]+3000&&ld32(T+160)==1037&&ld32(T+168)==ids[row]+4000);assert(closed==(result==2?1u:0u));if(result==2)assert((fades==std::vector<unsigned>{4376}));else assert(fades.empty());++cases;
 }
 std::cout<<"Reyvateil deeper source PASS "<<cases<<" cases\n";
}
