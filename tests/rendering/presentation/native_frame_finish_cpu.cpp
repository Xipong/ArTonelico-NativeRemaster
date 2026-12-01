#include "at1_frame_finish_source.hpp"
#include "ps2/generated.hpp"
#include <array>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace {
using namespace ps2;
constexpr unsigned display=0x1b00000,output=0x1800000,stack=0x1f00000,gp=0xc00000;
constexpr unsigned returned=0x12345678,suspended=0x12340000,game=0x1c00000;
struct Call {unsigned pc,arg;bool operator==(const Call&)const=default;};
std::vector<Call> calls;
unsigned timer{},sleep_mode{},suspend_at{},checks{},cases{},active_case{},preemptions{},snapshots{};
bool native_mode{},yield_loop{};
void check(bool value,const char *why) {++checks;if(!value)throw std::runtime_error(why);}
void callee(Cpu&,unsigned,unsigned,unsigned);
}
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on{};unsigned g_watch_base{},g_watch_end{};
void watch_hit(unsigned,unsigned,const char*) {throw std::runtime_error("frame finish touched retired output");}
std::uint32_t slow_ld32(unsigned at) {check(at==0x10000000,"unexpected frame MMIO read");return timer;}
std::uint64_t slow_ld64(unsigned) {throw std::runtime_error("unexpected frame 64-bit MMIO read");}
std::uint16_t slow_ld16(unsigned) {throw std::runtime_error("unexpected frame 16-bit MMIO read");}
std::uint8_t slow_ld8(unsigned) {throw std::runtime_error("unexpected frame 8-bit MMIO read");}
void slow_st64(unsigned,std::uint64_t) {throw std::runtime_error("frame finish attempted retired graphics transfer");}
void slow_st32(unsigned a,std::uint32_t v) {slow_st64(a,v);}
void slow_st16(unsigned a,std::uint16_t v) {slow_st64(a,v);}
void slow_st8(unsigned a,std::uint8_t v) {slow_st64(a,v);}
void slow_ld128(unsigned,Reg128&) {throw std::runtime_error("frame finish attempted FIFO read");}
void slow_st128(unsigned,const Reg128&) {throw std::runtime_error("frame finish attempted FIFO write");}
bool preempt(Cpu&) {if(yield_loop){++preemptions;return true;}return false;}
void breakpoint(Cpu&,unsigned) {throw std::runtime_error("frame cadence arithmetic trap");}
}
namespace {
#include "frame_finish_oracle.inc"
void callee(Cpu &c,unsigned unit,unsigned entry,unsigned depth) {
    if(unit==1) {
        const auto target=entry==264?0x106a0cu:entry==285?0x106c68u:0u;
        check(target!=0,"unexpected nested frame call");
        (native_mode?native:raw)(c,target,depth);return;
    }
    if((unit==0x8f && (entry==253 || entry==132 || entry==239)) || (unit==0x8b && entry==123)) {
        check(!native_mode,"native frame retained obsolete SDK work");c.pc=c.r[31].w[0];return;
    }
    unsigned target{};
    if(unit==0x11 && entry==69)target=0x1448a8;
    if(unit==0xe && entry==163)target=0x13a12c;
    if(unit==0 && entry==363)target=0x1028b8;
    if(unit==0x13 && entry==128)target=0x14d070;
    if(unit==0xa8 && entry==44)target=0x3a02f8;
    if(unit==0x8f && entry==128)target=0x33dc68;
    check(target!=0,"unexpected real frame callback");
    calls.push_back({target,target==0x13a12c || target==0x33dc68?c.r[4].w[0]:0});
    if(target==0x13a12c)st32(game,c.r[4].w[0]);
    if(target==0x1448a8)st32(game+4,ld32(game+4)+1);
    if(target==0x1028b8)st32(game+8,ld32(game+8)+1);
    if(target==0x3a02f8 || target==0x33dc68)st32(game+12,ld32(game+12)+1);
    if(target==0x14d070)set32(c.r[2],sleep_mode);
    c.pc=calls.size()==suspend_at?suspended:c.r[31].w[0];
}
Cpu seed(bool current,unsigned elapsed,unsigned target,unsigned pending,unsigned sleep) {
    g_watch_on=false;native_mode=current;timer=elapsed;sleep_mode=sleep;suspend_at=0;
    yield_loop=false;preemptions=0;snapshots=0;calls.clear();
    std::memset(PS2_RAM+display,0xa5,128);std::memset(PS2_RAM+output,0xb7,1024);
    std::memset(PS2_RAM+game,0,16);std::memset(PS2_SPR,0xd3,kScratchpadSize);
    st32(display,output+64);st32(display+4,output);st32(display+36,123);
    st32(display+48,pending?4:0);st32(display+64,1);st32(display+68,9);
    st32(display+72,target);st32(display+100,pending==2?0xffffffffu:0);
    st32(gp-32400,0x500000);st32(gp-32396,0x510000);st32(gp-32392,7);
    st32(0xade670+816,0x520000);
    Cpu c{};for(unsigned i=1;i<32;++i){c.r[i].d[0]=0x1234000000000000ull+i;c.r[i].d[1]=0x5678000000000000ull+i;}
    c.r[4].d[0]=display;c.r[28].d[0]=gp;c.r[29].d[0]=stack;c.r[31].d[0]=returned;c.budget=1000000;
    if(current){g_watch_base=output;g_watch_end=output+1024;g_watch_on=true;}
    return c;
}
void checkpoint(Cpu &c) {
    const Cpu saved=c;
    std::vector<std::uint8_t> ram(PS2_RAM,PS2_RAM+kRamSize);
    std::memset(PS2_RAM,0,kRamSize);c={};
    std::memcpy(PS2_RAM,ram.data(),ram.size());c=saved;
    source_memory_revision::replace_ram(PS2_RAM);++snapshots;
}
void run(Cpu &c,unsigned entry,bool snapshots_enabled=false) {
    unsigned pc=entry;
    for(unsigned steps=0;steps<200;++steps) {
        (native_mode?native:raw)(c,pc,0);
        if(c.pc==returned)return;
        if(snapshots_enabled)checkpoint(c);
        if(c.pc==suspended){pc=c.r[31].w[0];suspend_at=0;}
        else pc=c.pc&~kUnwind;
    }
    throw std::runtime_error("frame continuation did not finish");
}
std::array<unsigned,7> result() {
    return {ld32(display+36),ld32(display+68),ld32(gp-32392),
            ld32(game),ld32(game+4),ld32(game+8),ld32(game+12)};
}
void verify(const Cpu &c) {
    check(c.pc==returned && c.r[29].d[0]==stack,"frame return ABI changed");
    check(c.r[16].d[0]==0x1234000000000010ull && c.r[17].d[0]==0x1234000000000011ull,"frame callee-saved registers changed");
    check(ld32(display)==output+64 && ld32(display+4)==output,"frame touched a retired graphics cursor");
    for(unsigned i=0;i<kScratchpadSize;++i)check(PS2_SPR[i]==0xd3,"frame touched scratch output");
}
void cadence_case() {
    for(auto entry:{0x106a0cu,0x106b50u,0x106b6cu})for(unsigned pending=0;pending<3;++pending)
    for(auto elapsed:{0u,1u,261u,262u,263u,1048u})for(auto target:{0u,1u,4u})for(unsigned sleep=0;sleep<2;++sleep) {
        ++active_case;
        auto old=seed(false,elapsed,target,pending,sleep);run(old,entry);
        const auto expected=result();const auto callbacks=calls;
        auto current=seed(true,elapsed,target,pending,sleep);run(current,entry);
        check(result()==expected && calls==callbacks,"frame cadence or callbacks changed");
        const int delta=entry==0x106b6c?(pending==0?16:pending==2?19:31):(pending==0?17:pending==2?20:31);
        check(current.budget==old.budget+delta,"frame native instruction budget changed");
        verify(current);++cases;
    }
}
void suspend_case() {
    for(auto entry:{0x106a0cu,0x106b50u,0x106b6cu})for(unsigned sleep=0;sleep<2;++sleep) {
        auto baseline=seed(true,0,5,1,sleep);run(baseline,entry);
        const auto expected=result();const auto callbacks=calls;
        for(unsigned n=1;n<=callbacks.size();++n) {
            auto c=seed(true,0,5,1,sleep);suspend_at=n;run(c,entry,true);
            check(snapshots>0 && result()==expected && calls==callbacks,"frame callback checkpoint changed work");
            check(c.budget==baseline.budget,"frame callback checkpoint changed budget");verify(c);++cases;
        }
        if(entry!=0x106b6c) {
            auto c=seed(true,0,5,1,sleep);yield_loop=true;c.budget=-1;run(c,entry,true);
            check(preemptions==4 && snapshots>=4 && result()==expected && calls==callbacks,"frame loop checkpoint changed work");
            verify(c);++cases;
        }
    }
}
template<class F> void rejects(F call) {bool rejected{};try{call();}catch(const std::runtime_error&){rejected=true;}check(rejected,"frame accepted a retired or changed source");}
void guards_case() {
    for(auto entry:{0x106a0cu,0x106b6cu}) {
        auto c=seed(true,0,2,1,0);st8(entry,ld8(entry)^1);rejects([&]{native(c,entry);});
        st8(entry,ld8(entry)^1);c=seed(true,0,2,1,0);run(c,entry);verify(c);++cases;
    }
    for(auto pc:{0x106a38u,0x106a44u,0x106a4cu,0x106b28u,0x106b98u,0x106ba4u,0x106bacu,0x106bf0u,0x106c20u}) {
        auto c=seed(true,0,2,1,0);rejects([&]{native(c,pc);});++cases;
    }
    auto c=seed(true,0,2,1,0);suspend_at=1;native(c,0x106a0c);
    check(c.pc==suspended,"frame first callback did not suspend");const auto pc=c.r[31].w[0];
    checkpoint(c);st8(0x106a0c,ld8(0x106a0c)^1);rejects([&]{native(c,pc);});
    st8(0x106a0c,ld8(0x106a0c)^1);++cases;
}
}
int main(int argc,char **argv) {
    try {
        check(argc==3,"requires retail ELF and case");std::ifstream input(argv[1],std::ios::binary);
        check(bool(input),"missing ELF");input.seekg(0x1000);
        input.read(reinterpret_cast<char*>(PS2_RAM+0x100000),9938616);check(bool(input),"short ELF");
        source_memory_revision::replace_ram(PS2_RAM);const std::string test=argv[2];
        if(test=="cadence")cadence_case();else if(test=="suspend")suspend_case();else if(test=="guards")guards_case();else throw std::runtime_error("unknown case");
        std::printf("PASS %s: %u scenarios, %u checks\n",test.c_str(),cases,checks);return 0;
    }catch(const std::exception &error){std::fprintf(stderr,"FAIL case %u: %s\n",active_case,error.what());return 1;}
}
