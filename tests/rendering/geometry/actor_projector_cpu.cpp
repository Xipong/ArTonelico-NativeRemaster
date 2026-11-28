// The original code is materialized from the authenticated local test input.

#include "at1_scene_lists.hpp"
#include <algorithm>
#include <bit>
#include <cassert>
#include <cstdio>
#include <random>
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize],g_spr[kScratchpadSize];
bool g_watch_on;
std::uint32_t g_watch_base,g_watch_end;
unsigned calls;
bool stops;
bool preempt(Cpu&) { ++calls; return stops; }
void watch_hit(std::uint32_t,std::uint32_t,const char*) {}
std::uint32_t slow_ld32(std::uint32_t){__builtin_trap();}
void slow_ld128(std::uint32_t,Reg128&){__builtin_trap();}
void slow_st128(std::uint32_t,const Reg128&){__builtin_trap();}
void old(Cpu&c,unsigned idx) {
  switch(idx) {case 0: goto L_00128F2C; case 1: goto L_00128F48; default: goto L_00128FF8;}

#include "actor_projector_original.inc"
}
}
int main() {
 using namespace ps2;
 using namespace ps2::at1_scene_lists;
 std::mt19937 rng(0x128f2c);
 const auto bits=[](float x){return std::bit_cast<std::uint32_t>(x);};
 const auto regular=[&](float lo,float hi){return std::uniform_real_distribution<float>(lo,hi)(rng);};
 unsigned unwind=0,early=0,success=0;
 for(unsigned i=0;i<18000;++i) {
    Cpu start{};
    auto dst=(i&1)?256u:kScratchpadBase+256;
    auto src=(i&2)?1024u:kScratchpadBase+1024;
    const auto array=[&](auto addr){return fast<std::uint8_t>(addr);};
    const auto off=i%9==0?4u:0u;
    start.r[4].w[0]=dst+off;start.r[5].w[0]=src;
    const auto entry=i%3;
    for(auto j:{2,6,7,8,9,10,11,12,13,14,15,31}) for(auto &n:start.r[j].w) n=rng();
    start.r[6].sd[0]=std::int32_t(i%9)-2;
    start.r[11].d[0]=1;start.r[12].d[0]=0;
    start.r[14].sd[0]=std::int32_t(i%1200)-600;
    start.r[15].d[0]=i%2;
    start.r[31].w[0]&=~3u;
    start.vu0.vf[0].w[3]=bits(1.0f);
    for(int j=0;j<4;++j)start.vu0.vf[20+j].w[j]=bits(1.0f);
    for(unsigned j=0;j<8;++j) {
      std::uint32_t v[]{bits(regular(0,3800)),bits(regular(0,3800)),bits(regular(0,200)),bits(i%4 ? 1.f : regular(-2,2))};
      std::memcpy(array(src)+16*j,v,16);
    }
    for(unsigned j=0;j<128;++j) array(dst)[j]=rng();
    start.budget=std::int32_t(i%257)-80;
    stops=i%3!=0;
    auto a=start,b=start;
    std::uint8_t initial[128], expected[128];
    std::memcpy(initial,array(dst),128);
    calls=0;old(a,entry); const auto preempts=calls;
    std::memcpy(expected,array(dst),128);
    std::memcpy(array(dst),initial,128);
    calls=0;project_actor(b,static_cast<ActorProjectionEntry>(entry));
    assert(a.pc==b.pc && a.budget==b.budget && preempts==calls);
    assert(std::memcmp(a.r,b.r,sizeof(a.r))==0);
    assert(std::memcmp(&a.vu0,&b.vu0,sizeof(a.vu0))==0);
    assert(std::memcmp(array(dst),expected,128)==0);
    if(a.pc&1) ++unwind; else if (a.r[2].d[0]) ++early; else ++success;
 }
 assert(unwind && early && success);
 std::printf("actor retail differential: 18000; unwind=%u reject=%u accept=%u\n",unwind,early,success);
}
