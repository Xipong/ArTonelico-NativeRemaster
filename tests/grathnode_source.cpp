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

static constexpr unsigned O=0x1200000,SP=0x1e00000,CTX=0x1100000;
struct Call {unsigned pc,a,b,c,d; bool operator==(const Call&)const=default;};
static std::vector<Call> calls;
static int list_result=0;
static void hit(Cpu&c,unsigned pc){calls.push_back({pc,c.r[4].w[0],c.r[5].w[0],c.r[6].w[0],c.r[7].w[0]});c.pc=c.r[31].w[0];}
void unit_0071(Cpu&c,unsigned e,unsigned){
 switch(e){case 32:hit(c,0x2c42b8);break;case 206:hit(c,0x2c54f0);break;case 209:hit(c,0x2c5538);break;
 case 47:hit(c,0x2c4410);break;case 211:hit(c,0x2c5554);break;case 54:hit(c,0x2c44b0);break;
 case 75:assert(c.r[4].w[0]==O+1036);c.r[2].sd[0]=static_cast<std::int16_t>(ld16(O+2068));c.pc=c.r[31].w[0];break;
 case 213:hit(c,0x2c5570);break;case 56:hit(c,0x2c44cc);break;
 default:throw std::runtime_error("unexpected category endpoint "+std::to_string(e));}}
void unit_0086(Cpu&c,unsigned e,unsigned){
 switch(e){case 317:hit(c,0x31ada8);break;case 424:hit(c,0x31bf00);break;case 327:hit(c,0x31ae48);break;
 case 319:hit(c,0x31add8);c.r[2].sd[0]=list_result;break;case 321:hit(c,0x31adf4);break;
 default:throw std::runtime_error("unexpected list endpoint");}}
void unit_0087(Cpu&c,unsigned e,unsigned){
 switch(e){case 156:hit(c,0x31d610);break;case 167:hit(c,0x31d804);break;case 164:hit(c,0x31d7c0);break;
 case 192:hit(c,0x31dd74);break;case 173:hit(c,0x31dbc4);break;default:throw std::runtime_error("unexpected detail endpoint");}}
void unit_006F(Cpu&c,unsigned e,unsigned){if(e==455)hit(c,0x2bfa50);else if(e==465)hit(c,0x2bfb0c);else if(e==469)hit(c,0x2bfb44);else throw std::runtime_error("unexpected template endpoint");}
void unit_0004(Cpu&c,unsigned e,unsigned){assert(e==264);hit(c,0x11399c);}
void unit_000D(Cpu&c,unsigned e,unsigned){assert(e==91);hit(c,0x134c34);}
/* ORIGINAL_FUNCTIONS */
static Cpu cpu(){Cpu c{};c.budget=100000;c.r[4].w[0]=O;c.r[29].w[0]=SP;c.r[31].w[0]=0x765432;return c;}
static unsigned count(unsigned pc){return std::count_if(calls.begin(),calls.end(),[&](auto x){return x.pc==pc;});}
static Call call(unsigned pc){auto i=std::find_if(calls.begin(),calls.end(),[&](auto x){return x.pc==pc;});assert(i!=calls.end());return *i;}
int main(){
 auto c=cpu();grath_init(c,0,0);assert(c.pc==0x765432&&c.r[29].w[0]==SP);
 assert(ld32(O+24876)==1&&ld32(O+27888)==0xffffffff&&ld32(O+27892)==0xffffffff);
 assert(call(0x31d804).a==O+24880&&call(0x31d804).b==5);
 assert(call(0x2bfb0c).a==O+27472&&call(0x2bfb0c).b==16);
 calls.clear();c=cpu();grath_activate(c,0,0);assert(c.pc==0x765432&&c.r[29].w[0]==SP);assert(call(0x2c4410).a==O+1036&&call(0x2c5554).a==O+27780&&call(0x2c5554).b==0xa3aef8);
 unsigned cases=0;
 // Category/list outcomes are explicit captured widget boundaries, not modeled pad movement.
 for(unsigned category=0;category<8;++category)for(int previous:{-1,int(category),int((category+1)%8)})
 for(unsigned row:{0u,1u,7u,31u})for(int result:{-1,0,1,2})for(bool detail_changed:{false,true}){
  st16(O+2068,category);st32(O+27888,previous);st16(O+3296,row);
  const unsigned item=600+row;st16(O+22608+2*row,item);st32(O+27892,detail_changed?0xffffffff:item);
  st64(O+3296,ld64(O+3296)|(1ull<<57));calls.clear();list_result=result;c=cpu();grath_update(c,0,0);
  assert(c.pc==0x765432&&c.r[29].w[0]==SP&&c.r[2].sw[0]==(result==2?1:-1));
  assert(count(0x2c44b0)==1&&count(0x31add8)==1);
  if(previous!=int(category)){
   auto x=call(0x31bf00);assert(x.a==O+2192&&x.b==16&&x.c==category+9&&x.d==3);
   assert(count(0x31ae48)==unsigned(previous>=0));assert(!(ld64(O+3296)&(1ull<<57)));
   assert(ld32(O+27888)==category&&ld32(O+4436)==28192&&ld32(O+4440)==30784);
  }else{assert(count(0x31bf00)==0&&count(0x31ae48)==0);}
  assert(count(0x31d7c0)==unsigned(detail_changed)&&count(0x31dd74)==unsigned(detail_changed));
  if(detail_changed){auto x=call(0x31d7c0);assert(x.a==O+24880&&x.b==item);assert(ld32(O+27892)==item);}
  ++cases;
 }
 calls.clear();c=cpu();c.r[4].w[0]=CTX;c.r[5].w[0]=O;grath_draw(c,0,0);
 std::vector<unsigned> order;for(auto x:calls)order.push_back(x.pc);
 assert((order==std::vector<unsigned>{0x11399c,0x134c34,0x2bfb44,0x2c5570,0x2c44cc,0x31adf4,0x31dbc4}));
 assert(call(0x2c44cc).b==O+1036&&call(0x31adf4).b==O+2192&&call(0x31dbc4).b==O+24880);
 assert(c.pc==0x765432&&c.r[29].w[0]==SP);
 std::cout<<"Grathnode source PASS: "<<cases<<" routing cases\n";
}
