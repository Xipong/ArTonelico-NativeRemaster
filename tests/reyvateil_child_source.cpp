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

static constexpr unsigned O=0x1200000,SP=0x1e00000,TABLE=0xa3ad50;
static int selector_result=0,details=0;static unsigned child=99,song=99,portrait=99,bounds=0;
static std::vector<unsigned> fades;
static void done(Cpu&c){c.pc=c.r[31].w[0];}
void unit_006F(Cpu&c,unsigned e,unsigned){
 if(e==270){assert(c.r[4].w[0]==O+2532&&c.r[5].w[0]==0x417c30&&c.r[6].w[0]==3&&c.r[7].w[0]==1&&c.r[8].w[0]==O+3636&&c.r[9].w[0]==0);st32(O+2548,1);}
 else if(e==273)assert(c.r[4].w[0]==O+2532&&c.r[5].w[0]==34&&c.r[6].w[0]==50);
 else if(e==274){assert(c.r[4].w[0]==O+2532);c.r[2].sd[0]=selector_result;}
 else{assert(e==472&&c.r[4].w[0]==O+1036);++bounds;}
 done(c);
}
void unit_0071(Cpu&c,unsigned e,unsigned){assert(e==211&&c.r[4].w[0]==O+1344&&c.r[5].w[0]==0xa3ad60);done(c);}
void unit_0007(Cpu&c,unsigned e,unsigned){assert((e==117||e==118)&&c.r[4].w[0]==O+3660);fades.push_back(e);done(c);}
void unit_0075(Cpu&c,unsigned e,unsigned){assert(e==103&&c.r[4].w[0]==O);c.r[2].sd[0]=details;done(c);}
void unit_0072(Cpu&c,unsigned e,unsigned){assert(e==361);song=c.r[4].w[0];done(c);}
void unit_000C(Cpu&c,unsigned e,unsigned){assert(e==327);portrait=c.r[4].w[0];done(c);}
void unit_000F(Cpu&c,unsigned e,unsigned){assert(e==124&&c.r[4].w[0]==O&&c.r[31].w[0]==0x2d50b0);child=c.r[5].w[0];done(c);}
/* ORIGINAL_FUNCTIONS */
static Cpu cpu(){Cpu c{};c.budget=1000000;c.r[4].w[0]=O;c.r[29].w[0]=SP;c.r[31].w[0]=0x765432;return c;}
int main(int argc,char**argv){
 assert(argc==2);std::ifstream f(argv[1],std::ios::binary);f.read(reinterpret_cast<char*>(g_ram+TABLE),12);assert(f.gcount()==12);
 st8(O+2526,32);st8(O+2522,128);st8(O+2524,16);auto c=cpu();child_initialize(c,0,0);
 assert(c.pc==0x765432&&c.r[29].w[0]==SP&&ld8(O+2522)==32&&ld8(O+2524)==0);
 for(unsigned i=0;i<3;++i)assert(ld16(O+3636+8*i)==3&&ld16(O+3638+8*i)==3&&ld32(O+3640+8*i)==ld32(TABLE+4*i));
 unsigned cases=0;
 for(unsigned actor=0;actor<3;++actor)for(unsigned option=0;option<3;++option)for(int level:{-1,0,5})for(int count:{0,2})for(int result:{-1,0,1,2,5}){
  st16(O+3590,option);st32(O+7076,actor);st32(O+7136,unsigned(level));st8(O+3602,128);st8(O+3604,16);st8(O+3605,128);st8(O+3606,32);
  selector_result=result;details=count;child=song=portrait=99;bounds=0;fades.clear();c=cpu();child_update(c,0,0);
  assert(c.pc==0x765432&&c.r[29].w[0]==SP&&c.r[2].sw[0]==(result==2?1:-1));
  if(result==1){
   unsigned expected=option==0?(level>0?2:4):option==1&&count>0?5:99;
   assert(child==expected&&song==(option==2?actor:99)&&portrait==302+actor&&bounds==1);
   assert((fades==std::vector<unsigned>{117,118}));assert(ld8(O+3602)==128&&ld8(O+3604)==0);
  }else{assert(child==99&&song==99&&portrait==99&&bounds==0&&fades.empty());assert(ld8(O+3602)==(result==2?32:128));assert(ld8(O+3604)==(result==2?0:16));}
  ++cases;
 }
 std::cout<<"Reyvateil child source PASS: option labels and "<<cases<<" dispatch cases\n";
}
