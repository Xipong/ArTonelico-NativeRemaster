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
auto ld32(unsigned a){return load<std::uint32_t>(a);}auto ld64(unsigned a){return load<std::uint64_t>(a);}
void st8(unsigned a,std::uint8_t v){store(a,v);}
void st16(unsigned a,std::uint16_t v){store(a,v);}
void st32(unsigned a,std::uint32_t v){store(a,v);}void st64(unsigned a,std::uint64_t v){store(a,v);}
}
namespace gen {using namespace ps2;constexpr unsigned kMaxDepth=192,kUnwind=1;
unsigned stops,lookups,updates,errors,reports,names,locks,unlocks,archive,member;int lookup_result;
constexpr unsigned H=0x10000,Work=0x123450,Values[]{0x3456,0x789a,0xbcde};
void unit_00A9(Cpu&c,unsigned e,unsigned){assert(e==464&&c.r[4].w[0]==H);++stops;c.pc=c.r[31].w[0];}
void unit_00A7(Cpu&c,unsigned e,unsigned){assert(e==236&&stops==1);assert(c.r[4].w[0]==archive&&c.r[5].w[0]==member&&c.r[6].w[0]==Work);++lookups;for(unsigned i=0;i<3;++i)st32(c.r[7+i].w[0],Values[i]);set32(c.r[2],lookup_result);c.pc=c.r[31].w[0];}
void unit_00A6(Cpu&c,unsigned e,unsigned){if(e==181)++locks;else if(e==182)++unlocks;else if(e==208)++errors;else if(e==219){assert(c.r[4].w[0]==archive&&c.r[5].w[0]==member&&c.r[7].w[0]==16);++names;}else if(e==211)++reports;else throw std::runtime_error("unexpected dependency");c.pc=c.r[31].w[0];}
void unit_00A8(Cpu&c,unsigned e,unsigned depth){assert(e==265);goto L_003A2288;
#include "original_child_flag_slice.inc"
}
void unit_00AA(Cpu&c,unsigned e,unsigned depth){
 if(e==278)goto L_003A9C58;
 assert(e==275&&stops==1&&lookups==1&&c.r[4].w[0]==H&&c.r[5].w[0]==0);
 assert(load<std::uint8_t>(H+1)==1&&load<std::uint8_t>(H+2)==1&&load<std::uint8_t>(H+172)==1);
 assert(ld32(H+180)==Work&&ld32(H+184)==Values[0]&&ld32(H+188)==Values[1]&&ld32(H+192)==Values[2]);++updates;
 goto L_003A9C18;
#include "original_flag_slice.inc"
}
// Actual original admission code, with explicit downstream/lookup observers.
void start_inner(Cpu&c,unsigned depth){goto L_003AA3C8;
#include "original_start_slice.inc"
}
}
int main(){using namespace ps2;using namespace gen;unsigned cases=0;
for(unsigned profile=0;profile<5;++profile)for(unsigned child:{0u,0x20000u})for(unsigned a:{0u,2u})for(unsigned m:{0u,17u,120u}){
 std::fill(ram.begin()+H,ram.begin()+H+200,0x5a);st32(H+4,child);st32(0x20000+156,0xcafebabe);st32(H+176,Work);st32(H+8,profile==3?0:0x1020304);
 const auto before=std::vector<unsigned char>(ram.begin()+H,ram.begin()+H+200);
 archive=a;member=m;lookup_result=profile==1?-1:profile==2?1:0;stops=lookups=updates=errors=reports=names=locks=unlocks=0;
 Cpu c{};set32(c.r[4],profile==0?0:H);set32(c.r[5],a);set32(c.r[6],m);set32(c.r[29],0x1f00000);set32(c.r[31],0xdeadbeef);for(unsigned i=16;i<=18;++i)set32(c.r[i],0x12340000+i);c.budget=10000;
 start_inner(c,0);
 assert(c.pc==0xdeadbeef&&c.r[29].w[0]==0x1f00000);for(unsigned i=16;i<=18;++i)assert(c.r[i].w[0]==0x12340000+i);
 assert(stops==(profile!=0)&&lookups==(profile!=0));assert(errors==(profile==0));assert(updates==(profile==4));assert(locks==(profile==4)&&unlocks==locks);assert(names==(profile==3)&&reports==(profile==3));
 auto expected=before;
 if(profile==3){expected[1]=6;expected[96]=expected[97]=255;}
 if(profile==4){expected[152]=0;expected[1]=expected[2]=expected[172]=1;unsigned values[]{Work,Values[0],Values[1],Values[2]};for(unsigned i=0;i<4;++i)std::memcpy(expected.data()+180+4*i,&values[i],4);}
 assert(std::equal(expected.begin(),expected.end(),ram.begin()+H));assert(ld32(0x20000+156)==(profile==4&&child?0u:0xcafebabeu));++cases;
}
assert(cases==60);std::cout<<cases<<" original StartAfs admission cases; supplied lookup, no SIF/IOP ownership\n";
}
