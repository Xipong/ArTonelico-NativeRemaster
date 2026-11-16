// Test-only contracts for external queue/history calls; callback instructions
// themselves are extracted unchanged from pinned generated source at test time.
#include "ps2/cpu.hpp"
#include <array>
#include <cassert>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <vector>
namespace proof {
using namespace ps2;
std::array<std::uint8_t,0x100000> ram{};
constexpr unsigned H=0x1000,T=0x2000,D=0x3000,J=0x4000,Q=0x5000,V=0x6000;
constexpr unsigned kMaxDepth=64;
unsigned snapshots=0,restores=0,queuePosition=0,resets=0,acquired=0,consumed=0;
std::vector<unsigned> calls;
template<class U> U load(unsigned p){assert(p<=ram.size()-sizeof(U));U v;std::memcpy(&v,ram.data()+p,sizeof v);return v;}
template<class U> void store(unsigned p,U v){assert(p<=ram.size()-sizeof(U));std::memcpy(ram.data()+p,&v,sizeof v);}
auto ld8(unsigned p){return load<std::uint8_t>(p);}auto ld16(unsigned p){return load<std::uint16_t>(p);}auto ld32(unsigned p){return load<std::uint32_t>(p);}auto ld64(unsigned p){return load<std::uint64_t>(p);}
void st8(unsigned p,std::uint8_t v){store(p,v);}void st16(unsigned p,std::uint16_t v){store(p,v);}void st32(unsigned p,std::uint32_t v){store(p,v);}void st64(unsigned p,std::uint64_t v){store(p,v);}
void set32(Reg128&r,unsigned v){r.sd[0]=static_cast<std::int32_t>(v);}
bool preempt(Cpu&){throw std::runtime_error("unexpected preemption");}
// Getter/setter contracts are directly mapped to source 3A24C8/24E0/2510,
// 3A23B8/23A8/23C8/2278/2398. History wrappers are 3A2698/26B0.
void unit_00A8(Cpu&c,unsigned entry,unsigned){
 assert(c.r[4].w[0]==T);calls.push_back(entry);
 switch(entry){
 case 283:set32(c.r[2],ld32(D+40));break;case 284:set32(c.r[2],ld32(D+44));break;case 285:set32(c.r[2],ld32(D+48));break;
 case 274:st32(T+64,c.r[5].w[0]);break;case 273:st32(T+60,c.r[5].w[0]);break;case 275:st32(T+68,c.r[5].w[0]);break;case 264:st32(T+52,c.r[5].w[0]);break;
 case 272:st32(T+72,c.r[5].w[0]);st32(T+76,c.r[6].w[0]);break;
 case 298:++snapshots;for(unsigned i=0;i<4;++i)st16(D+172+i*2,ld16(J+std::array<unsigned,4>{40,44,42,46}[i]));for(unsigned i=0;i<3;++i)st16(D+166+i*2,ld16(J+52+i*2));break;
 case 299:++restores;for(unsigned i=0;i<4;++i)st16(J+std::array<unsigned,4>{40,44,42,46}[i],ld16(D+172+i*2));for(unsigned i=0;i<3;++i)st16(J+52+i*2,ld16(D+166+i*2));break;
 default:throw std::runtime_error("unknown wrapper");}
 c.pc=c.r[31].w[0];
}
void unit_00A6(Cpu&,unsigned,unsigned){throw std::runtime_error("original callback reported insufficient source bytes");}
// Source queue vtable contracts: acquire(mode1,n,descriptor), retire(mode0,
// descriptor), reset(). No actual I/O, decode or arbitrary callback success.
void call(Cpu&c,unsigned target,unsigned){
 assert(c.r[4].w[0]==Q);
 if(target==0x100){assert(c.r[5].w[0]==1);acquired=c.r[6].w[0];st32(c.r[7].w[0],0x7000);st32(c.r[7].w[0]+4,acquired);}
 else if(target==0x104){assert(c.r[5].w[0]==0);assert(ld32(c.r[6].w[0])==0x7000);assert(ld32(c.r[6].w[0]+4)==acquired);queuePosition+=acquired;consumed+=acquired;}
 else if(target==0x108){queuePosition=0;++resets;}
 else throw std::runtime_error("unknown queue callback");
 c.pc=c.r[31].w[0];
}
}
#include "native_music_loop_aot.inc"
int main(){using namespace proof;unsigned cases=0;
 for(unsigned start:{32u,64u,1024u})for(unsigned length:{32u,128u,2048u})for(unsigned mode:{1u,2u,3u})for(unsigned enabled:{0u,1u}){
  ram={};calls.clear();snapshots=restores=resets=consumed=acquired=0;queuePosition=0;
  const auto startByte=64+start/32*36;
  st32(H+4,T);st32(H+20,Q);st32(T+4,D);st32(D+8,J);st32(Q,V);st32(V+24,0x100);st32(V+32,0x104);st32(V+20,0x108);
  st8(H+2,mode);st8(H+108,enabled);st32(H+80,64);st32(H+76,7);
  st32(D+40,start);st32(D+44,startByte);st32(D+48,start+length);st32(D+136,999);st32(T+44,start);st32(T+64,start);
  for(unsigned i=0;i<4;++i)st16(J+40+i*2,100+i);for(unsigned i=0;i<3;++i)st16(J+52+i*2,200+i);
  auto cpu=[](){Cpu c{};c.r[4].w[0]=H;c.r[29].w[0]=0x80000;c.r[31].w[0]=0xdead;c.budget=100000;return c;};
  auto c=cpu();original_intro::run(c);assert(c.pc==0xdead&&c.r[29].w[0]==0x80000);
  assert(snapshots==1&&restores==0&&ld32(H+144)==length);assert(ld32(T+52)==start&&ld32(T+60)==length&&ld32(T+64)==0&&ld32(T+68)==startByte);assert(ld32(T+72)==0x3aaa38&&ld32(T+76)==H);assert(ld32(H+76)==7);
  for(unsigned lap=0;lap<3;++lap){
   st32(T+64,length);st32(T+52,start+length);st32(D+136,999+(lap+1)*length);st32(T+44,start+(lap+1)*length);
   for(unsigned i=0;i<4;++i)st16(J+40+i*2,800+i);for(unsigned i=0;i<3;++i)st16(J+52+i*2,900+i);
   auto oldCounter=ld32(D+136),oldPublished=ld32(T+44);c=cpu();original_repeat::run(c);
   assert(c.pc==0xdead&&c.r[29].w[0]==0x80000);assert(ld32(D+136)==oldCounter&&ld32(T+44)==oldPublished);
   if((mode==2||mode==3)&&!enabled){assert(ld32(T+60)==0xffffffff&&ld32(T+64)==length&&ld32(T+52)==start+length);assert(restores==0&&consumed==0&&ld32(H+76)==7);}
   else{assert(ld32(H+144)==length);assert(ld32(T+52)==start&&ld32(T+60)==length&&ld32(T+64)==0&&ld32(T+68)==startByte);assert(ld32(H+76)==8+lap&&restores==lap+1);for(unsigned i=0;i<4;++i)assert(ld16(J+40+i*2)==100+i);for(unsigned i=0;i<3;++i)assert(ld16(J+52+i*2)==200+i);if(mode==2)assert(queuePosition==startByte&&resets==lap+1);else assert(queuePosition==64*(lap+1));}
  }++cases;
 }
 std::cout<<"{\"cases\":"<<cases<<",\"wraps_per_case\":3,\"actual_callbacks\":true}\n";
}
