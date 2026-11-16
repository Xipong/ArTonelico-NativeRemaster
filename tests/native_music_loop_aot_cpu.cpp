// Test-only contracts for external queue/history calls; callback instructions
// themselves are extracted unchanged from pinned generated source at test time.
#include "ps2/cpu.hpp"
#include "at1_native_music.hpp"
#include <array>
#include <cassert>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <vector>
namespace ps2 {bool g_watch_on=false;alignas(16) std::uint8_t g_ram[32<<20]{};std::uint8_t g_spr[16384]{};}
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
using namespace ps2::at1_native_music;
LoopMapper shadow;
LoopCapture capture(unsigned pc){LoopCapture e{};e.pc=pc;e.generation=1;e.member=17;e.h=H;e.t=T;e.d=D;e.j=J;
 constexpr unsigned to[]{44,48,52,60,64,68,72,76},dd[]{24,32,40,44,48,52,72,76,104,112,136,140,144,148},jo[]{12,20,16,28,32,36};
 e.h_values={ld8(H+2),ld8(H+108),ld32(H+76),ld32(H+80),ld32(H+140),ld32(H+144),ld32(H+196)};
 for(unsigned i=0;i<8;++i)e.t_values[i]=ld32(T+to[i]);for(unsigned i=0;i<14;++i)e.d_values[i]=ld32(D+dd[i]);
 e.d_values[14]=ld16(D+36);e.d_values[15]=ld16(D+38);e.d_values[16]=48000;e.d_values[17]=32;e.d_values[18]=2;e.d_values[19]=18;e.d_values[20]=0x12020403;
 for(unsigned i=0;i<6;++i)e.j_values[i]=ld32(J+jo[i]);
 const auto hash=[](std::array<unsigned,7> p){std::uint64_t v=14695981039346656037ull;for(auto a:p){v^=ld16(a);v*=1099511628211ull;}return v;};
 e.saved_history_hash=hash({D+166,D+168,D+170,D+172,D+174,D+176,D+178});e.current_history_hash=hash({J+52,J+54,J+56,J+40,J+44,J+42,J+46});return e;}
void observe_loop(Cpu&,unsigned pc){shadow.consume(capture(pc));}
void publish(unsigned n){st32(J+12,3);st32(J+20,2);st32(J+16,n/16);st32(J+28,n/16);st32(D+112,n);
 const auto previous=shadow;const auto candidate=shadow.consume(capture(0x399688));if(!candidate.candidate)std::cerr<<"reject n="<<n<<" start="<<shadow.start<<" phase="<<unsigned(previous.phase)<<" cursor="<<shadow.cursor<<" T52="<<ld32(T+52)<<" D136="<<ld32(D+136)<<" expected="<<shadow.baseline+shadow.published<<" T68="<<ld32(T+68)<<" segment="<<shadow.segment<<" T60="<<ld32(T+60)<<" callback="<<std::hex<<ld32(T+72)<<std::dec<<"\n";assert(candidate.candidate&&candidate.frames==n&&candidate.source_frame==ld32(T+52));
 for(auto p:{T+44,T+52,T+64,D+136})st32(p,ld32(p)+n);for(auto p:{T+48,T+68})st32(p,ld32(p)+n/32*36);
 shadow.consume(capture(0x3a1d44));assert(shadow.phase!=LoopMapPhase::Rejected);}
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
  st32(D+40,start);st32(D+44,startByte);st32(D+48,start+length);st32(D+136,9999);st32(T+44,start);st32(T+64,start);
  for(unsigned i=0;i<4;++i)st16(J+40+i*2,100+i);for(unsigned i=0;i<3;++i)st16(J+52+i*2,200+i);
  auto cpu=[](){Cpu c{};c.r[4].w[0]=H;c.r[29].w[0]=0x80000;c.r[31].w[0]=0xdead;c.budget=100000;return c;};
  shadow={};st32(D+24,start+length);st16(D+36,1);st32(D+52,startByte+length/32*36);
  st32(D+136,9999-start);st32(T+44,0);st32(T+64,0);st32(T+52,0);st32(T+60,start);st32(T+68,64);st32(T+48,64);st32(T+72,0x3aa980);st32(T+76,H);
  auto head=capture(0x3a1608);head.header_bytes=64;head.header_version=3;head.header_hash=42;shadow.consume(head);assert(shadow.phase==LoopMapPhase::Intro);
  publish(start);
  auto c=cpu();original_intro::run(c);assert(shadow.phase==LoopMapPhase::Body);assert(c.pc==0xdead&&c.r[29].w[0]==0x80000);
  assert(snapshots==1&&restores==0&&ld32(H+144)==length);assert(ld32(T+52)==start&&ld32(T+60)==length&&ld32(T+64)==0&&ld32(T+68)==startByte);assert(ld32(T+72)==0x3aaa38&&ld32(T+76)==H);assert(ld32(H+76)==7);
  for(unsigned lap=0;lap<3;++lap){
   if(shadow.phase==LoopMapPhase::Body)publish(length);
   st32(T+64,length);st32(T+52,start+length);st32(D+136,9999+(lap+1)*length);st32(T+44,start+(lap+1)*length);
   for(unsigned i=0;i<4;++i)st16(J+40+i*2,800+i);for(unsigned i=0;i<3;++i)st16(J+52+i*2,900+i);
   auto oldCounter=ld32(D+136),oldPublished=ld32(T+44);c=cpu();original_repeat::run(c);
   assert(((mode==2||mode==3)&&!enabled)?shadow.phase==LoopMapPhase::Rejected:shadow.phase==LoopMapPhase::Body);
   assert(c.pc==0xdead&&c.r[29].w[0]==0x80000);assert(ld32(D+136)==oldCounter&&ld32(T+44)==oldPublished);
   if((mode==2||mode==3)&&!enabled){assert(ld32(T+60)==0xffffffff&&ld32(T+64)==length&&ld32(T+52)==start+length);assert(restores==0&&consumed==0&&ld32(H+76)==7);}
   else{assert(ld32(H+144)==length);assert(ld32(T+52)==start&&ld32(T+60)==length&&ld32(T+64)==0&&ld32(T+68)==startByte);assert(ld32(H+76)==8+lap&&restores==lap+1);for(unsigned i=0;i<4;++i)assert(ld16(J+40+i*2)==100+i);for(unsigned i=0;i<3;++i)assert(ld16(J+52+i*2)==200+i);if(mode==2)assert(queuePosition==startByte&&resets==lap+1);else assert(queuePosition==64*(lap+1));}
  }++cases;
 }
 std::cout<<"{\"cases\":"<<cases<<",\"wraps_per_case\":3,\"actual_callbacks\":true}\n";
}
