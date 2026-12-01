#include "at1_scene_fade.hpp"
#include "ps2/generated.hpp"
#include <array>
#include <cassert>
#include <bit>
#include <cstring>
#include <vector>
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on{};unsigned g_watch_base{},g_watch_end{};
void watch_hit(unsigned,unsigned,const char*){std::abort();}
#define LOAD(N,T) T slow_ld##N(unsigned){std::abort();}
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
#define STORE(N,T) void slow_st##N(unsigned,T){std::abort();}
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
void slow_ld128(unsigned,Reg128&){std::abort();}
void slow_st128(unsigned,const Reg128&){std::abort();}
}
using namespace ps2;
namespace {
constexpr unsigned display=0x200000,parameters=0x200100,stack=0x300000,returned=0x112233;
std::vector<std::array<unsigned,2>> changes;
std::vector<screen_source::Draw> draws;
bool native_mode{};
unsigned initial_cursor{},initial_capacity{};
void material(Cpu &c){changes.push_back({c.r[5].w[0],c.r[6].w[0]});c.pc=c.r[31].w[0];}
void flush(Cpu &c){assert(!native_mode);assert(c.r[4].w[0]==display);st32(display,kScratchpadBase);st32(display+48,0);c.pc=c.r[31].w[0];}
void integer(Cpu &c){set32(c.r[2],fp::cvt_w_s(c.f[12]));c.pc=c.r[31].w[0];}
bool submitted(Cpu &,const screen_source::Draw &draw){
    assert(ld32(display)==initial_cursor && ld32(display+48)==initial_capacity);draws.push_back(draw);return true;
}
/* SOURCE_ORACLE */
/* NATIVE_SOURCE */
Cpu fresh(float opacity,unsigned kind,bool prefix){
    Cpu c{};set32(c.r[4],display);set32(c.r[5],parameters);set32(c.r[29],stack);set32(c.r[31],returned);
    c.r[16].d[0]=53;c.r[17].d[0]=71;c.r[18].d[0]=93;c.budget=100000;
    std::memset(g_spr,0xa5,kScratchpadSize);
    st32(display,kScratchpadBase+(prefix?32:0));st32(display+4,kScratchpadBase);st32(display+48,prefix?2:0);
    initial_cursor=ld32(display);initial_capacity=ld32(display+48);
    for(unsigned i=0;i<4;++i)st32(parameters+4*i,std::bit_cast<unsigned>(std::array{27648.f,29184.f,37888.f,36352.f}[i]));
    st32(parameters+16,std::bit_cast<unsigned>(opacity));st16(parameters+20,kind);
    for(unsigned i=0;i<3;++i)st32(parameters+32+4*i,std::bit_cast<unsigned>(float(31+63*i)));
    st64(0x58ddf0,0x3023400000008001ull);st64(0x58ddf8,0xfffffffffffff551ull);
    changes.clear();draws.clear();return c;
}
}
int main(){
    screen_source::submit.store(submitted);
    for(bool prefix:{false,true})for(unsigned kind:{0u,1u,2u})
    for(float opacity:{0.f,.1f,-.1f,1.f,-1.f,127.f,255.f,300.f}){
        native_mode=false;
        auto old=fresh(opacity,kind,prefix);retail(old);assert(old.pc==returned);
        const auto expected_changes=changes;
        const unsigned offset=prefix?32:0;
        std::array<unsigned,16> expected{};
        std::memcpy(expected.data(),g_spr+offset,64);
        native_mode=true;
        auto current=fresh(opacity,kind,prefix);native(current);assert(current.pc==returned);
        assert(ld32(display)==initial_cursor && ld32(display+48)==initial_capacity);
        assert(changes==expected_changes);
        assert(current.r[16].d[0]==53 && current.r[17].d[0]==71 && current.r[18].d[0]==93);
        for(unsigned i=0;i<kScratchpadSize;++i)assert(g_spr[i]==0xa5);
        if(opacity==0){assert(draws.empty());continue;}
        assert(draws.size()==1);
        const auto &d=draws.front();assert(d.count==2 && !d.textured && d.blend);
        const auto rgba=(expected[4]&255)|((expected[5]&255)<<8)|((expected[6]&255)<<16)|((expected[7]&255)<<24);
        for(unsigned i=0;i<2;++i){
            const auto &v=d.vertices[i];
            assert(v.x==(expected[8+4*i]&65535) && v.y==(expected[9+4*i]&65535));
            assert(v.z==expected[10+4*i] && v.rgba==rgba);
        }
        assert(d.material.color_value==((0x3f800000ull<<32)|rgba));
    }
}
