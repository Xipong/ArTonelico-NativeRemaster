#include "at1_encounter_gauge.hpp"
#include "ps2/cpu.hpp"
#include "ps2/memory.hpp"

#include <array>
#include <cassert>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace ps2 {
alignas(64) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
#define LOAD(N,T) T slow_ld##N(std::uint32_t) { throw std::runtime_error("unexpected slow load"); }
#define STORE(N,T) void slow_st##N(std::uint32_t,T) { throw std::runtime_error("unexpected slow store"); }
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
#undef LOAD
#undef STORE
}
namespace {
using namespace ps2;
using namespace ps2::at1_encounter_gauge;
constexpr unsigned kWidget=0x1900000,kContext=0x1700000;
constexpr std::array sprites{0x415c4cu,kFillSprite,0x415c38u};

Cpu prepared(unsigned progress) {
    Cpu c{};
    c.r[29].w[0]=0x1e00000;
    c.r[31].w[0]=kDrawReturn;
    c.r[4].w[0]=kContext;
    c.r[18].w[0]=kContext;
    st32(0x1cae50,0x0c046418u);st32(0x1cae54,0x0240202du);
    c.r[16].w[0]=100;
    c.r[17].w[0]=kWidget;
    c.budget=1000000;
    st16(kWidget+36,1);
    st32(kWidget+4,(1728-3)*16+9);
    st32(kWidget+8,(1824+6)*16+4);
    st8(kWidget+87,static_cast<std::uint8_t>(progress));
    for(unsigned i=0;i<sprites.size();++i) {
        std::memset(g_ram+kList+48*i,0,48);
        std::memset(g_ram+sprites[i],int(0x41+i),20);
        st32(kList+48*i,sprites[i]);
        st32(kList+48*i+28,0x27123456u+i);
    }
    prepare_fill(c); // Real producer-side field mutations, never builds a GIF packet.
    return c;
}

void compare(const PreparedSprite &p,unsigned index) {
    assert(std::memcmp(p.descriptor.data(),g_ram+kList+48*index,48)==0);
    assert(std::memcmp(p.sprite.data(),g_ram+sprites[index],20)==0);
}
bool equal(const PreparedDraw &a,const PreparedDraw &b) {
    if(a.x!=b.x || a.y!=b.y || a.count!=b.count)return false;
    for(unsigned i=0;i<a.sprites.size();++i)
        if(a.sprites[i].descriptor!=b.sprites[i].descriptor || a.sprites[i].sprite!=b.sprites[i].sprite)return false;
    return true;
}
}
int main() {
    using namespace ps2;
    using namespace ps2::at1_encounter_gauge;
    for(unsigned progress=0;progress<=100;++progress) {
        const auto cpu=prepared(progress);
        const std::vector<std::uint8_t> ram_before(g_ram,g_ram+kRamSize);
        std::array<std::uint8_t,kScratchpadSize> scratch{};
        std::memcpy(scratch.data(),g_spr,scratch.size());
        Cpu cpu_before;
        std::memcpy(&cpu_before,&cpu,sizeof cpu);
        PreparedDraw candidate;
        constexpr unsigned capture=0x1d00000;
        const bool probe=progress==61;
        bool joined=false;
        if(probe)defer_ram_write(capture,1,[&](std::uint8_t *dst){*dst=123;joined=true;});
        assert(capture_prepared_draw(cpu,candidate));
        auto before_jal=cpu;
        before_jal.r[4].w[0]=kWidget+80; // Old HSV argument, not the future a0.
        before_jal.r[31].w[0]=0x1cadb4; // Return address before 1CAE50 changes it.
        PreparedDraw from_caller;
        assert(capture_prepared_draw_before_call(before_jal,from_caller) && equal(from_caller,candidate));
        assert(std::memcmp(&cpu_before,&cpu,sizeof cpu)==0);
        assert(std::memcmp(ram_before.data(),g_ram,kRamSize)==0);
        assert(std::memcmp(scratch.data(),g_spr,scratch.size())==0);
        if(probe) {
            assert(!joined);
            assert(ld8(capture)==123 && joined);
        }
        assert(candidate.count==(progress?3u:2u) && candidate.x==-3 && candidate.y==6);
        compare(candidate.sprites[0],0);
        if(progress)compare(candidate.sprites[1],1);
        compare(candidate.sprites[candidate.count-1],2);
        const auto old=candidate;
        st8(sprites[0]+19,0x30);
        st8(kList+28,0x30);
        assert(equal(candidate,old)); // Owns bytes even after original owner mutates.
    }
    constexpr unsigned faults=14;
    for(unsigned bad=0;bad<faults;++bad) {
        auto cpu=prepared(61);
        PreparedDraw prior;
        assert(capture_prepared_draw(cpu,prior));
        if(bad==0)cpu.r[31].w[0]=kDrawReturn+4;
        if(bad==1)cpu.r[4].w[0]=kRamSize-4;
        if(bad==2)cpu.r[5].w[0]=kList+48;
        if(bad==3)cpu.r[6].w[0]+=1;
        if(bad==4)cpu.r[7].w[0]+=1;
        if(bad==5)cpu.r[16].w[0]=101;
        if(bad==6)cpu.r[17].w[0]=kRamSize-4;
        if(bad==7)st16(kWidget+36,0);
        if(bad==8)st8(kWidget+87,0xff);
        if(bad==9)st16(kFillSprite+2,0);
        if(bad==10)st16(kFillSprite+10,0);
        if(bad==11)st16(kFillDescriptor+4,0);
        if(bad==12)st32(kList,sprites[1]); // Same atlas, wrong authoring role.
        if(bad==13)st16(kList+96+12,30); // No partial accept for foreign frame kind.
        auto after=prior;
        assert(!capture_prepared_draw(cpu,after) && equal(prior,after));
    }
    auto cpu=prepared(61);
    PreparedDraw prior;
    assert(capture_prepared_draw(cpu,prior));
    auto unchanged=prior;
    st32(0x1cae54,0);
    assert(!capture_prepared_draw_before_call(cpu,unchanged) && equal(unchanged,prior));
    cpu=prepared(61);cpu.r[18].w[0]=0; // JAL delay-slot a0 is foreign.
    assert(!capture_prepared_draw_before_call(cpu,unchanged) && equal(unchanged,prior));
    std::cout<<"101 prepared encounter inputs + "<<faults<<" atomic refusal cases\n";
}
