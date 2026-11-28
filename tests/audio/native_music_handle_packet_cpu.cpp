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
constexpr unsigned Records=0x8f2750,Channels=0x20000,Array=0x30000,Packet=0x40000,Handle=0xabc123;
unsigned allocs,creates,bindings,failchannel;bool reject;
void done(Cpu&c){c.pc=c.r[31].w[0];}
void unit_00B5(Cpu&c,unsigned e,unsigned){assert(e==158);assert(c.r[6].w[0]==100);std::memset(&ram[c.r[4].w[0]],0,100);done(c);}
void unit_00AD(Cpu&c,unsigned e,unsigned){assert(e==406||e==408);if(e==406){unsigned i=allocs++;set32(c.r[2],i==failchannel?0:Channels+32*i);}done(c);}
void unit_00A8(Cpu&c,unsigned e,unsigned){assert(e==81);done(c);}
void unit_00B0(Cpu&c,unsigned e,unsigned){assert(e==123);assert(c.r[4].w[0]==0x50000+32*bindings);assert(c.r[6].w[0]==Channels+32*bindings);set32(c.r[2],0x70000+32*bindings++);done(c);}
void unit_00AC(Cpu&c,unsigned e,unsigned){assert(e==396&&c.r[4].w[0]==8);assert(c.r[6].w[0]==4&&c.r[8].w[0]==1);unsigned a=c.r[5].w[0];assert(ld32(a)==2&&ld32(a+4)==0&&ld32(a+8)==0x900&&ld32(a+12)==0x901);++creates;set32(c.r[2],reject?0:Handle);done(c);}
void call(Cpu&c,unsigned t,unsigned){assert(t==0x123400);set32(c.r[2],256);done(c);}
void constructor(Cpu&c,unsigned depth){goto L_003B8608;
#include "constructor.inc"
}
void packet(Cpu&c,unsigned depth){goto L_003B7AB0;
#include "packet.inc"
}
Cpu cpu(){Cpu c{};set32(c.r[29],0x1f00000);set32(c.r[31],0xdeadbeef);c.budget=100000;return c;}
void returned(const Cpu&c){assert(c.pc==0xdeadbeef&&c.r[29].w[0]==0x1f00000);}
}
int main(){using namespace ps2;using namespace gen;unsigned cases=0;
for(unsigned free:{0u,7u,15u,16u})for(unsigned fault:{0u,1u,2u}){
 std::fill(ram.begin(),ram.end(),0);for(unsigned i=0;i<free;++i)st8(Records+i*100,2);
 for(unsigned i=0;i<2;++i){st32(Channels+32*i+4,0x900+i);st32(Channels+32*i+8,0xa00+i);st32(Array+4*i,0x50000+32*i);st32(0x50000+32*i,0x60000);}
 st32(0x60000+36,0x123400);allocs=creates=bindings=0;reject=fault==1;failchannel=fault==2?1:99;
 auto c=cpu();set32(c.r[4],Array);set32(c.r[5],2);constructor(c,0);returned(c);
 if(free==16||fault){assert(c.r[2].w[0]==0);assert(bindings==0);assert(creates==(free<16&&fault==1));}
 else {unsigned record=Records+100*free;assert(c.r[2].w[0]==record&&ld32(record+32)==Handle&&ld8(record)==1);assert(allocs==2&&creates==1&&bindings==2);
  // Exercise the full original serializer. Constructor defaults may emit setup commands;
  // they are consumed first. This is local serialization, not an IOP acknowledgment.
  c=cpu();set32(c.r[5],Packet);packet(c,0);returned(c);
  for(unsigned run:{1u,0u,1u}){st8(record+80,run);std::fill(ram.begin()+Packet,ram.begin()+Packet+4096,0x5a);c=cpu();set32(c.r[5],Packet);packet(c,0);returned(c);assert(ld32(Packet)==1);assert(ld16(Packet+16)==2);assert(ld32(Packet+20)==Handle);assert(ld32(Packet+24)==run);assert(ld8(record+81)==run);assert(ld32(Packet+32)==0x5a5a5a5a);
   c=cpu();set32(c.r[5],Packet);packet(c,0);assert(ld32(Packet)==0);
  }
 }
 ++cases;
}
std::cout<<cases<<" original constructor cases; exact RPC reply handle in pause/resume packets; supplied allocation/RPC boundaries\n";
}
