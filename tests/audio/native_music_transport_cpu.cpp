#include <cassert>
#include <cstring>
#include <iostream>
#include <vector>
#include <stdexcept>
#include "ps2/cpu.hpp"
#include "ps2/mmi.hpp"
namespace ps2 {
std::vector<unsigned char> ram(32*1024*1024);
void set32(Reg128&r,std::uint32_t x){r.sd[0]=static_cast<std::int32_t>(x);}
bool preempt(Cpu&){throw std::runtime_error("unexpected preemption");}
template<class T>T load(unsigned a){assert(a<=ram.size()&&sizeof(T)<=ram.size()-a);T v;std::memcpy(&v,&ram[a],sizeof v);return v;}
template<class T>void store(unsigned a,T v){assert(a<=ram.size()&&sizeof(T)<=ram.size()-a);std::memcpy(&ram[a],&v,sizeof v);}
auto ld8(unsigned a){return load<std::uint8_t>(a);}auto ld16(unsigned a){return load<std::uint16_t>(a);}
auto ld32(unsigned a){return load<std::uint32_t>(a);}auto ld64(unsigned a){return load<std::uint64_t>(a);}
void st8(unsigned a,std::uint8_t v){store(a,v);}
void st16(unsigned a,std::uint16_t v){store(a,v);}
void st32(unsigned a,std::uint32_t v){store(a,v);}void st64(unsigned a,std::uint64_t v){store(a,v);}
}


namespace gen {using namespace ps2;constexpr unsigned kMaxDepth=192,kUnwind=1;
constexpr unsigned T=0x10000,Buf=0x20000,Ack=0x30000,Record=0x8f2750,Handle=0xabc123;
unsigned serialized,responses,dmas,caches;bool retry;
void packet(Cpu&,unsigned);
void call(Cpu&c,unsigned t,unsigned depth){unsigned ret=c.r[31].w[0];if(t==0x3b7ab0){assert(c.r[4].w[0]==0&&c.r[5].w[0]==Buf&&c.r[6].w[0]==4096);++serialized;packet(c,depth);}else {assert(t==0x123400&&c.r[4].w[0]==0x55&&c.r[5].w[0]==Buf&&c.r[6].w[0]==4096);++responses;c.pc=ret;}}
void unit_0090(Cpu&c,unsigned e,unsigned){if(e==384||e==390){++caches;}else {assert(e==328&&c.r[4].w[0]==T+48&&c.r[5].w[0]==1);assert(ld32(T+48)==Buf&&ld32(T+52)==0x80000&&ld32(T+56)==4160&&ld32(T+60)==0);assert(ld32(Buf)==1&&ld16(Buf+16)==2&&ld32(Buf+20)==Handle&&ld32(Buf+24)==1);++dmas;set32(c.r[2],retry&&dmas==1?0:73);}c.pc=c.r[31].w[0];}
void packet(Cpu&c,unsigned depth){goto L_003B7AB0;
#include "packet.inc"
}
void registration(Cpu&c,unsigned depth){goto L_003B2F30;
#include "registration.inc"
}
void pump(Cpu&c,unsigned depth){goto L_003B2F40;
#include "pump.inc"
}
Cpu cpu(){Cpu c{};set32(c.r[29],0x1f00000);set32(c.r[31],0xdeadbeef);c.budget=100000;return c;}
void invoke(){auto c=cpu();set32(c.r[4],T);pump(c,0);assert(c.pc==0xdeadbeef&&c.r[29].w[0]==0x1f00000);}
void setup(){std::fill(ram.begin(),ram.end(),0);serialized=responses=dmas=caches=0;st8(T,1);st8(T+2,1);st32(T+12,Buf);st32(T+16,4096);st32(T+20,Ack);st32(T+24,0x80000);st32(T+28,4160);st32(T+32,0x123400);st32(T+36,0x55);st32(0x8e84ac,1);st8(Record,1);st32(Record+32,Handle);st8(Record+80,1);auto c=cpu();set32(c.r[4],T);set32(c.r[5],0x3b7ab0);set32(c.r[6],0);registration(c,0);assert(ld32(T+40)==0x3b7ab0&&ld32(T+44)==0);}
}
int main(){using namespace gen;using namespace ps2;unsigned cases=0;
for(bool retrydma:{false,true}){
 retry=retrydma;setup();invoke();assert(serialized==1&&dmas==(retry?2u:1u)&&responses==0);assert(ld8(T+1)==1&&ld32(T+8)==1&&ld32(Ack+60)==1&&ld32(T+64)==73);
 invoke();assert(serialized==1&&responses==0); // no acknowledgment: no overwrite/re-send
 st32(Ack+60,2);st8(T+2,0);invoke();assert(responses==1&&serialized==1&&ld8(T+1)==0&&ld32(T+8)==2);++cases;
}
for(unsigned disabled:{0u,1u}){setup();if(disabled)st32(0x8e84ac,0);else st8(T+2,0);invoke();assert(serialized==0&&dmas==0&&responses==0);++cases;}
std::cout<<cases<<" original transport pump cases; exact callback registration and packet DMA boundary, supplied ACK/cache/DMA replies\n";
}
