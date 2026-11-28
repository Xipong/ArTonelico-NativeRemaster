// Raw retail loop bodies are extracted locally after the ELF/AOT pins pass.
#include "at1_qmap_atlas.hpp"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on{},stop_requested{};
std::uint32_t g_watch_base{},g_watch_end{};
unsigned preempts{};
std::vector<std::array<unsigned,2>> stores;
bool preempt(Cpu &) { ++preempts;return stop_requested; }
void watch_hit(unsigned at,unsigned value,const char *) { stores.push_back({at,value}); }
std::uint8_t slow_ld8(unsigned){std::abort();}
std::uint16_t slow_ld16(unsigned){std::abort();}
std::uint32_t slow_ld32(unsigned){std::abort();}
std::uint64_t slow_ld64(unsigned){std::abort();}
void slow_ld128(unsigned,Reg128 &){std::abort();}
void slow_st8(unsigned,std::uint8_t){std::abort();}
void slow_st16(unsigned,std::uint16_t){std::abort();}
void slow_st32(unsigned,std::uint32_t){std::abort();}
void slow_st64(unsigned,std::uint64_t){std::abort();}
void slow_st128(unsigned,const Reg128 &){std::abort();}
}
using namespace ps2;
static void project2(Cpu &c) {
#include "retail_qmap_kind2_project.inc"
}
static void project3(Cpu &c) {
#include "retail_qmap_kind3_project.inc"
}
static void project4(Cpu &c) {
#include "retail_qmap_kind4_project.inc"
}
static void clip2(Cpu &c) {
#include "retail_qmap_kind2_clip.inc"
}
static void clip3(Cpu &c) {
#include "retail_qmap_kind3_clip.inc"
}
static void clip4(Cpu &c) {
#include "retail_qmap_kind4_clip.inc"
}

template<unsigned Kind,bool Clip> static bool exercise(std::mt19937 &rng,unsigned &yielded) {
    constexpr unsigned count=Kind==3 ? 4 : 2;
    constexpr unsigned resume=Clip ? (Kind==2 ? 0x15cdd4 : Kind==3 ? 0x15dc14 : 0x15d498)
                                   : (Kind==2 ? 0x15cc18 : Kind==3 ? 0x15da48 : 0x15d2dc);
    using Fn=void(*)(Cpu &);
    const Fn original=Clip ? (Kind==2 ? clip2 : Kind==3 ? clip3 : clip4)
                           : (Kind==2 ? project2 : Kind==3 ? project3 : project4);
    std::array<std::uint8_t,512> input{},expected{};
    for(unsigned i=0;i<4096;++i) {
        const auto base=i%4==0 ? kScratchpadBase+1024 : 0x120000u;
        auto *mem=fast<std::uint8_t>(base);
        for(auto &b:input)b=std::uint8_t(rng());
        std::memcpy(mem,input.data(),input.size());
        Cpu seed{};
        for(auto &r:seed.r)for(auto &w:r.w)w=rng();
        for(auto &f:seed.f)f=rng();
        const auto first=i%count;
        set32(seed.r[29],base);
        set32(seed.r[12],first);
        seed.budget=int(i%199)-60;
        seed.pc=0x10abcdef;
        if constexpr(Clip) {
            for(unsigned v=0;v<count;++v) {
                const auto at=(count==4 ? 160 : 96)+16*v;
                store(mem+at,std::uint32_t(16*(int(rng()%1200)+1500)+(rng()&15u)));
                store(mem+at+4,std::uint32_t(16*(int(rng()%1000)+1500)+(rng()&15u)));
                store(mem+at+8,std::uint32_t(rng()));
            }
            for(unsigned r=8;r<12;++r)seed.r[r].d[0]=rng()&1u;
            set32(seed.r[13],16*first);
            seed.f[5]=seed.f[3]=0;
            seed.f[4]=std::bit_cast<unsigned>(640.f);
            seed.f[2]=std::bit_cast<unsigned>(448.f);
        } else {
            const auto source=base+32,destination=base+(i%5==0 ? 48 : 256)+(i%7==0 ? 1 : 0);
            for(unsigned v=0;v<count;++v) {
                const std::array<float,4> point{float(int(rng()%7000)-2000),
                    float(int(rng()%5000)-2000),float(int(rng()%500)-100),i%6 ? 1.f : -1.f};
                std::memcpy(mem+32+16*v,point.data(),sizeof(point));
            }
            set32(seed.r[10],source);set32(seed.r[11],destination);
            set32(seed.r[9],count);set32(seed.r[15],16*first);
            seed.vu0.vf[0].f[3]=1.f;
            for(unsigned c=0;c<4;++c)seed.vu0.vf[20+c].f[c]=1.f;
            seed.vu0.vf[23].f[0]=1728.f;seed.vu0.vf[23].f[1]=1824.f;
        }
        std::memcpy(input.data(),mem,input.size());
        g_watch_on=i%3==0;g_watch_base=base;g_watch_end=base+input.size();
        stop_requested=i%3!=1;
        auto a=seed,b=seed;
        stores.clear();preempts=0;original(a);
        const auto writes=stores;const auto calls=preempts;
        std::memcpy(expected.data(),mem,expected.size());
        std::memcpy(mem,input.data(),input.size());
        stores.clear();preempts=0;
        if constexpr(Clip) at1_qmap_atlas::accumulate_clip_flags<count==4 ? 160 : 96,count,resume>(b);
        else at1_qmap_atlas::project_corners<resume>(b,[](const Cpu &) noexcept {});
        if(std::memcmp(&a,&b,sizeof a) || std::memcmp(mem,expected.data(),expected.size()) ||
           writes!=stores || calls!=preempts) {
            std::fprintf(stderr,"Qmap compact kind %u %s case %u differs\n",Kind,Clip?"clip":"project",i);
            return false;
        }
        yielded+=(a.pc==(resume|kUnwind));
    }
    return true;
}
int main() {
    std::mt19937 rng(0x15d848);
    unsigned yielded=0;
    if(!exercise<2,false>(rng,yielded)||!exercise<3,false>(rng,yielded)||!exercise<4,false>(rng,yielded)||
       !exercise<2,true>(rng,yielded)||!exercise<3,true>(rng,yielded)||!exercise<4,true>(rng,yielded)||!yielded)
        return 1;
    std::printf("Qmap compact geometry: 24576 exact projection/clip states, %u yields\n",yielded);
}
