#include "at1_hse_screen.hpp"
#include "ps2/generated.hpp"
#include <array>
#include <cassert>
#include <bit>
#include <cmath>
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
constexpr unsigned display=0x200000,actor=0x200100,part=0x200300,stack=0x300000;
constexpr unsigned texture_index=7,texture=0xadeae0+320*texture_index;
std::vector<screen_source::Draw> draws;
std::vector<unsigned> calls;
void trig(Cpu &c,unsigned which){
    calls.push_back(which);const auto angle=std::bit_cast<float>(c.f[12]);
    c.f[0]=std::bit_cast<unsigned>(which==287?std::sin(angle):std::cos(angle));c.pc=c.r[31].w[0];
}
bool submitted(Cpu &,const screen_source::Draw &draw){draws.push_back(draw);return true;}
/* SOURCE_FUNCTIONS */
Cpu fresh(unsigned flip,unsigned uv,unsigned fog,unsigned alpha){
    Cpu c{};set32(c.r[13],kScratchpadBase);set32(c.r[16],display);set32(c.r[17],texture_index);
    set32(c.r[18],actor);set32(c.r[19],part);set32(c.r[20],51);set32(c.r[21],24);
    set32(c.r[22],texture_index);set32(c.r[23],311);set32(c.r[29],stack);set32(c.r[30],32);
    c.f[22]=std::bit_cast<unsigned>(3.14159265358979323846f/2048.f);c.budget=100000;
    std::memset(g_spr,0xa5,kScratchpadSize);st32(display,kScratchpadBase);
    st32(actor+116,(alpha<<24)|0x776655);st16(actor+132,193);
    st64(actor+144,std::uint64_t(flip&3)<<33);
    st16(part,uv);st16(part+2,uv);st32(part+20,0x155u|(flip>>2));
    st32(stack+12,23);st32(stack+16,std::uint32_t(-37));st32(stack+20,83);
    st32(stack+24,1728*16+123);st32(stack+28,1824*16+123);st32(stack+32,0xfffffef0);
    st32(stack+40,fog);
    st64(0xa76df0,0x60bb400000008001ull);st64(0xa76df8,0xa0ba400000008001ull);
    st64(0xa76e00,0xffff434343434316ull);
    st64(texture+32,0x20158785dd30b0c0ull);st16(texture+16,1);st16(texture+306,3);
    draws.clear();calls.clear();return c;
}
unsigned word(const std::array<std::uint8_t,176> &bytes,unsigned at){
    unsigned value;std::memcpy(&value,bytes.data()+at,4);return value;
}
}
int main(){
    screen_source::submit.store(submitted);
    for(bool rotated:{false,true})for(unsigned flip=0;flip<16;++flip)
    for(unsigned uv:{0u,1u,224u,255u})for(unsigned fog:{0u,0xff0u,0x8ff0u})for(unsigned alpha:{0u,128u}){
        auto c=fresh(flip,uv,fog,alpha);if(rotated)retail_1(c);else retail_0(c);
        std::array<std::uint8_t,176> expected{};std::memcpy(expected.data(),g_spr,expected.size());
        const auto expected_calls=calls;
        c=fresh(flip,uv,fog,alpha);if(rotated)native_1(c);else native_0(c);
        assert(calls==expected_calls && draws.size()==1);
        for(unsigned i=0;i<kScratchpadSize;++i)assert(g_spr[i]==0xa5);
        assert(ld32(display)==kScratchpadBase);
        const auto &d=draws.front();assert(d.count==(rotated?4:2));
        assert(d.material_only==bool(fog&0x8000));
        assert(d.texture.image.object==texture && d.texture.palette.image.bank==3);
        const auto rgba=(word(expected,32)&255)|((word(expected,36)&255)<<8)|((word(expected,40)&255)<<16)|((word(expected,44)&255)<<24);
        for(unsigned i=0;i<d.count;++i){
            const auto &v=d.vertices[i];const unsigned at=48+32*i;
            assert(v.u==(word(expected,at)&16383) && v.v==(word(expected,at+4)&16383));
            assert(v.x==(word(expected,at+16)&65535) && v.y==(word(expected,at+20)&65535));
            assert(v.z==((word(expected,at+24)>>4)&0xffffff));
            assert(v.fog==std::uint8_t(word(expected,at+28)>>4) && v.rgba==rgba);
        }
        assert(d.material.primitive_value==(rotated?0x174u:0x176u));
        assert(d.material.color_value==((0x3f800000ull<<32)|rgba));
        const auto &last=d.vertices[d.count-1];assert(d.material.uv_value==(last.u|(std::uint64_t(last.v)<<16)));
    }
}
