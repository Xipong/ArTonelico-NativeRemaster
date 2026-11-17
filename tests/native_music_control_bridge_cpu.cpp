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
void st32(unsigned a,std::uint32_t v){store(a,v);}void st64(unsigned a,std::uint64_t v){store(a,v);}
}
namespace gen {using namespace ps2;constexpr unsigned kMaxDepth=192,kUnwind=1;
struct Control{unsigned handle;int mode;};
std::vector<Control> observed;unsigned flushes;
// Observe original downstream call boundaries only; no SIF/IOP/device stand-in.
void unit_00A9(Cpu&c,unsigned e,unsigned){assert(e==464);observed.push_back({c.r[4].w[0],0});c.pc=c.r[31].w[0];}
void unit_00AA(Cpu&c,unsigned e,unsigned){assert(e==220);assert(c.r[5].w[0]<=1);observed.push_back({c.r[4].w[0],c.r[5].w[0]?1:2});c.pc=c.r[31].w[0];}
void unit_00A8(Cpu&c,unsigned e,unsigned){assert(e==34);++flushes;c.pc=c.r[31].w[0];}
void control_bridge(Cpu&c,unsigned depth){goto L_00148348;
#include "original_control_slice.inc"
}
}
int main(){using namespace ps2;
const unsigned archives[]{0,1,0,0},members[]{7,7,9,7};unsigned cases=0;
for(int mode:{-1,0,1,2,3})for(unsigned archive:{0u,1u,2u})for(int member:{-1,7,9,99}){
 for(unsigned k=0;k<4;++k){st32(0xc40720+4*k,0x10000+0x100*k);st32(0xc40730+12*k,archives[k]);st32(0xc40734+12*k,members[k]);st32(0xc40738+12*k,0xface0000+k);}
 const auto before=std::vector<unsigned char>(ram.begin()+0xc40720,ram.begin()+0xc40760);
 Cpu c{};set32(c.r[4],mode);set32(c.r[5],archive);set32(c.r[6],member);set32(c.r[29],0x1f00000);set32(c.r[31],0xdeadbeef);
 for(unsigned i=16;i<24;++i)set32(c.r[i],0x12340000+i);set32(c.r[30],0x987654);c.budget=10000;
 gen::observed.clear();gen::flushes=0;gen::control_bridge(c,0);
 std::vector<gen::Control> expected;
 if(mode>=0&&mode<=2)for(unsigned k=0;k<4;++k)if(archives[k]==archive&&(member==-1||members[k]==unsigned(member)))expected.push_back({0x10000+0x100*k,mode});
 assert(gen::observed.size()==expected.size());for(unsigned i=0;i<expected.size();++i){assert(gen::observed[i].handle==expected[i].handle);assert(gen::observed[i].mode==expected[i].mode);}
 assert(gen::flushes==1&&c.pc==0xdeadbeef&&c.r[29].w[0]==0x1f00000);
 for(unsigned i=16;i<24;++i)assert(c.r[i].w[0]==0x12340000+i);assert(c.r[30].w[0]==0x987654);
 assert(std::equal(before.begin(),before.end(),ram.begin()+0xc40720));++cases;
}
assert(cases==60);std::cout<<cases<<" original stop/pause/resume selectors; no playback or SIF takeover\n";
}
