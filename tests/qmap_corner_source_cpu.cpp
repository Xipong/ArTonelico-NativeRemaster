// Execute exact, locally generated retail prefixes against the native owner.
// No game or GPU is started; the comparison includes guest store order.
#include "at1_qmap_atlas.hpp"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
bool g_watch_on{};
std::uint32_t g_watch_base{},g_watch_end{};
std::vector<std::array<unsigned,2>> watched_stores;
void watch_hit(unsigned a,unsigned v,const char*) {watched_stores.push_back({a,v});}
std::uint16_t slow_ld16(unsigned){std::abort();}
std::uint32_t slow_ld32(unsigned){std::abort();}
std::uint64_t slow_ld64(unsigned){std::abort();}
void slow_ld128(unsigned,Reg128 &){std::abort();}
void slow_st32(unsigned,std::uint32_t){std::abort();}
void slow_st64(unsigned,std::uint64_t){std::abort();}
void slow_st128(unsigned,const Reg128 &){std::abort();}
}

using namespace ps2;
static void retail_sprite(Cpu &c) {
#include "retail_sprite_corner_source.inc"
}
static void retail_quad(Cpu &c) {
#include "retail_quad_corner_source.inc"
}

template<unsigned Count> static bool exercise(std::mt19937 &rng) {
    constexpr unsigned frame=Count==2 ? 192 : 288;
    constexpr unsigned base=0x100000, window=512;
    constexpr unsigned caller=0x110000;
    std::array<std::uint8_t,window> input{}, passed{};
    std::array<std::uint8_t,128> data{};
    for(unsigned i=0;i<4096;++i) {
        // Normal aligned RAM, watched RAM, MMIO-free scratchpad, unaligned
        // SP, and deliberately aliased source/temporary or caller fields.
        const auto mode=i%8;
        const auto at=mode==3 ? kScratchpadBase+1024u : base;
        const auto sp=at+frame+32+(mode==2 ? 1u : 0u);
        auto *mem=fast<std::uint8_t>(at);
        for(auto &b:input) b=std::uint8_t(rng());
        for(auto &b:data) b=std::uint8_t(rng());
        for(unsigned a:{0x992c58u,0x992c78u,0xa77cecu,0xa77cf8u,0xc265d0u,caller})
            for(unsigned k=0;k<32;k+=4) store(PS2_RAM+a+k,std::uint32_t(rng()));
        std::memcpy(PS2_RAM+caller+128,data.data(),data.size());

        Cpu seed{};
        for(auto &r:seed.r) for(auto &w:r.w) w=rng();
        for(auto &f:seed.f) f=rng();
        seed.budget=int(rng()%800)-400;
        set32(seed.r[29],sp);
        set32(seed.r[4],mode==5 ? at+48 : caller);
        set32(seed.r[5],mode==4 ? at+32+32+12*Count :
                        mode==6 ? at+32+32+16*Count : caller+128);
        g_watch_on=mode==1 || mode==3;
        g_watch_base=at; g_watch_end=at+window;
        auto a=seed,b=seed;
        std::memcpy(mem,input.data(),window);
        watched_stores.clear();
        if constexpr(Count==2) retail_sprite(a); else retail_quad(a);
        const auto stores=watched_stores;
        std::memcpy(passed.data(),mem,window);
        std::memcpy(mem,input.data(),window);
        watched_stores.clear();
        at1_qmap_atlas::prepare_source_corners<Count>(b);
        if(std::memcmp(&a,&b,sizeof a) || std::memcmp(mem,passed.data(),window) ||
           stores!=watched_stores) {
            std::fprintf(stderr,"Qmap source: %u corners, case %u (mode %u) differs\n",Count,i,mode);
            return false;
        }
    }
    return true;
}

int main() {
    std::mt19937 rng(0x3375d003u);
    if(!exercise<2>(rng) || !exercise<4>(rng)) return 1;
    std::puts("Qmap local corner intake: 8192 exact CPU, guest frame and watched store traces");
}
