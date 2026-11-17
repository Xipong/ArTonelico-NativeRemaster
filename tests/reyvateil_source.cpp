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

static constexpr unsigned O=0x1200000,SP=0x1e00000,ACTORS=0x1300000,TABLE=0x6f2028;
static constexpr unsigned actors[]={1,2,7};
static unsigned availability=0,popup_count=0,child_calls=0,looked_up=0;
static int selector_result=0;
static std::vector<int> portraits;
static void done(Cpu&c){c.pc=c.r[31].w[0];}
void unit_0021(Cpu&c,unsigned e,unsigned){
 unsigned id=c.r[4].w[0];auto i=std::find(std::begin(actors),std::end(actors),id);assert(i!=std::end(actors));
 if(e==377)c.r[2].w[0]=(availability>>(i-std::begin(actors)))&1;
 else if(e==236){looked_up=id;c.r[2].w[0]=ACTORS+256*id;}
 else throw std::runtime_error("unexpected actor lookup");
 done(c);
}
void unit_006F(Cpu&c,unsigned e,unsigned){
 if(e==270){assert(c.r[4].w[0]==O+1452&&c.r[5].w[0]==0x417c30&&c.r[7].w[0]==1&&c.r[8].w[0]==O+3612&&c.r[9].w[0]==0);popup_count=c.r[6].w[0];}
 else if(e==273){assert(c.r[4].w[0]==O+1452&&c.r[5].w[0]==34&&c.r[6].w[0]==50);}
 else if(e==274){assert(c.r[4].w[0]==O+1452);c.r[2].sd[0]=selector_result;}
 else throw std::runtime_error("unexpected actor popup");
 done(c);
}
void unit_0071(Cpu&c,unsigned e,unsigned){assert(e==211&&c.r[4].w[0]==O+1344&&c.r[5].w[0]==0xa3acf8);done(c);}
void unit_0007(Cpu&c,unsigned e,unsigned){assert(e==116&&(c.r[4].w[0]==O+3660||c.r[4].w[0]==O+3760));done(c);}
void unit_000C(Cpu&c,unsigned e,unsigned){assert(e==327);portraits.push_back(c.r[4].sw[0]);done(c);}
void unit_000F(Cpu&c,unsigned e,unsigned){assert(e==124&&c.r[4].w[0]==O&&c.r[5].w[0]==1);++child_calls;done(c);}
/* ORIGINAL_FUNCTIONS */
static Cpu cpu(){Cpu c{};c.budget=1000000;c.r[4].w[0]=O;c.r[29].w[0]=SP;c.r[31].w[0]=0x765432;return c;}
int main(int argc,char**argv){
 assert(argc==2);std::ifstream f(argv[1],std::ios::binary);f.read(reinterpret_cast<char*>(g_ram+TABLE),32);assert(f.gcount()==32);
 for(unsigned mask=0;mask<8;++mask){
  availability=mask;popup_count=99;auto c=cpu();reyv_initialize(c,0,0);
  unsigned row=0;for(unsigned i=0;i<3;++i)if(mask&(1u<<i)){assert(ld16(O+3612+row*8)==3&&ld16(O+3614+row*8)==3&&ld32(O+3616+row*8)==ld32(TABLE+4*actors[i]));++row;}
  assert(popup_count==row&&c.pc==0x765432&&c.r[29].w[0]==SP);
 }
 unsigned cases=0;
 for(unsigned row=0;row<3;++row)for(int level:{-1,0,5,6,10,11,127})for(int result:{-1,0,1,2,3})for(bool same_portrait:{false,true}){
  st16(O+2510,row);st8(ACTORS+256*actors[row]+73,std::uint8_t(level));st32(0xc3ee20,same_portrait?302+row:0xffffffff);
  st32(0xc3ee28,77);st32(0xc3ee2c,9);st8(O+2525,64);st8(O+2522,1);st8(O+2524,8);
  selector_result=result;child_calls=0;looked_up=0;portraits.clear();auto c=cpu();reyv_update(c,0,0);
  assert(c.pc==0x765432&&c.r[29].w[0]==SP&&c.r[2].sw[0]==(result==2?1:-1));
  assert(looked_up==actors[row]&&ld32(O+7076)==row);assert(std::int32_t(ld32(O+7136))==std::min(level,row<2?10:5));
  assert(portraits.size()==unsigned(!same_portrait));if(!same_portrait){assert(portraits[0]==int(302+row)&&ld32(0xc3ee28)==0&&ld32(0xc3ee2c)==4);}else{assert(ld32(0xc3ee28)==77&&ld32(0xc3ee2c)==9);}
  assert(child_calls==unsigned(result==1));if(result==1)assert(ld8(O+2522)==64&&ld8(O+2524)==0);
  ++cases;
 }
 std::cout<<"Reyvateil source PASS: 8 availability, "<<cases<<" root routing cases\n";
}
