// Authenticated generated producer and packet slices are appended by the Python driver.
#include "at1_widescreen.hpp"
#include "ps2/memory.hpp"
#include "ps2/mmi.hpp"
#include <array>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <vector>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{};
alignas(16) std::uint8_t g_spr[kScratchpadSize]{};
bool g_watch_on=false;
std::uint32_t g_watch_base=0,g_watch_end=0;
void watch_hit(std::uint32_t,std::uint32_t,const char*) { throw std::runtime_error("unexpected watch"); }
#define LOAD(N,T) T slow_ld##N(std::uint32_t) { throw std::runtime_error("unexpected slow load"); }
#define STORE(N,T) void slow_st##N(std::uint32_t,T) { throw std::runtime_error("unexpected slow store"); }
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
#undef LOAD
#undef STORE
void slow_ld128(std::uint32_t,Reg128&) { throw std::runtime_error("unexpected slow load128"); }
void slow_st128(std::uint32_t,const Reg128&) { throw std::runtime_error("unexpected slow store128"); }
bool preempt(Cpu&) { throw std::runtime_error("unexpected preemption"); }
}
using namespace ps2;
using namespace ps2::at1_widescreen;
void unit_0005(Cpu&,unsigned,unsigned);
void unit_0006(Cpu&,unsigned,unsigned);
void unit_000F(Cpu&,unsigned,unsigned);
void unit_0010(Cpu&,unsigned,unsigned);

void check(bool ok,const char *message) { if (!ok) throw std::runtime_error(message); }
// Already uploaded retail bank 54; no GS software model in this fixture.
void unit_0003(Cpu &c,unsigned entry,unsigned) {
    check(entry==175,"unexpected texture state call");
    c.pc=c.r[31].w[0];
}
void unit_0001(Cpu&,unsigned,unsigned) { throw std::runtime_error("unexpected DMA flush"); }
void unit_0004(Cpu&,unsigned,unsigned) { throw std::runtime_error("unexpected texture upload"); }

namespace {
constexpr unsigned kList=0x417990,kClone=0x1910000,kTexture=0xae2e60,kFlags=0xc3fb98;
constexpr unsigned kSp=0x1e00000,kContext=0x1700000,kBuffer=0x1800000,kReturn=0x11111110;
constexpr std::uint64_t kTex0=0x20958905de408900; // Matching draw 516, render frame 9000.
using Packet=std::array<std::uint64_t,10>;
enum class Route { dialogue, foreign_caller, cloned_list, wrong_atlas };
struct Draw {
    Packet packet{};
    bool emitted=false;
    std::array<std::uint8_t,96> descriptor{};
    unsigned pending=0;
};

Draw draw(const std::vector<std::uint8_t> &elf,unsigned phase, Route route=Route::dialogue,
          bool visible=true, unsigned tick=0) {
    std::memcpy(g_ram+kList,elf.data()+kList-0xff000,96);
    st32(kList+32,phase);
    st32(kList+36,tick);
    if (route==Route::wrong_atlas) st32(kList,0x410fa4); // Still in the same atlas.
    std::memset(g_ram+kContext,0,64);
    std::memset(g_ram+kBuffer,0,128);
    st32(kContext,kBuffer);
    st64(kTexture+32,kTex0);
    st64(0xa7a778,0x80808080);
    st32(0xa7a798,0);
    st8(kFlags+2414,1); // The dialogue consumes this draw latch.
    st8(kFlags+2417,visible);

    Cpu c{};
    c.budget=1000000;
    c.r[4].w[0]=kContext;
    c.r[29].w[0]=kSp;
    c.r[31].w[0]=kReturn;
    unsigned ret=kReturn;
    if (route==Route::foreign_caller) {
        c.r[5].w[0]=kFlags+2417;
        c.r[31].w[0]=ret=0x308478; // Retail non-dialogue caller of 1430e0.
        unit_0010(c,295,0);
    } else if (route==Route::cloned_list) {
        // Enter the exact list function with otherwise valid caller frames;
        // isolate record identity from the already-tested call-chain guard.
        std::memcpy(g_ram+kClone,g_ram+kList,96);
        st32(kSp,0x13e940);
        c.r[5].w[0]=kClone;
        c.r[6].w[0]=582;
        c.r[7].w[0]=385;
        c.r[31].w[0]=ret=0x143110;
        unit_0006(c,77,0);
    } else {
        unit_000F(c,279,0); // 13e918, including its original visibility gates.
    }
    check(c.pc==ret && c.r[29].w[0]==kSp,"advance return/stack ABI");
    Draw out;
    const unsigned descriptor=route==Route::cloned_list?kClone:kList;
    std::memcpy(out.descriptor.data(),g_ram+descriptor,out.descriptor.size());
    out.pending=ld8(kFlags+2414);
    out.emitted=ld32(kContext)!=kBuffer;
    check(out.emitted==visible && ld32(kContext)==kBuffer+(visible?sizeof(Packet):0),"advance packet count");
    if (visible) std::memcpy(out.packet.data(),g_ram+kBuffer,sizeof(Packet));
    return out;
}

unsigned fixed_x(std::uint64_t xyz) { return xyz&0xffff; }
void compare_draw(const Draw &expected,const Draw &actual) {
    check(expected.packet==actual.packet && expected.emitted==actual.emitted,"advance changed an unrelated packet byte");
    check(expected.descriptor==actual.descriptor && expected.pending==actual.pending,"advance changed guest animation/flags");
}
}

int main(int argc,char **argv) { try {
    check(argc==2,"expected retail ELF path");
    std::ifstream input(argv[1],std::ios::binary);
    std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(input)),{});
    check(elf.size()==9974324,"retail ELF size");
    std::memcpy(g_ram+0x100000,elf.data()+0x1000,9938616);
    auto &patch=session();
    std::array<Draw,6> classic;
    for (unsigned i=0;i<classic.size();++i) {
        // Tick 5 steps the producer through each animation-frame transition.
        classic[i]=draw(elf,i,Route::dialogue,true,5);
        const auto &p=classic[i].packet;
        check(p[2]==342 && p[3]==kTex0 && p[4]==0x80808080,"advance PRIM/TEX0/RGBA");
        check(p[6]==(36960ull|(35344ull<<16)) && p[8]==(37472ull|(35968ull<<16)),"advance XYZ disagrees with draw 516");
    }
    check(classic[3].packet[5]==(1544ull|(8ull<<16)) &&
          classic[3].packet[7]==(2056ull|(632ull<<16)),"animation phase 3 UV disagrees with draw 516");
    const auto foreign=draw(elf,3,Route::foreign_caller), clone=draw(elf,3,Route::cloned_list);
    const auto wrong=draw(elf,3,Route::wrong_atlas), hidden=draw(elf,3,Route::dialogue,false);
    std::string error;
    check(patch.bind_cold_boot(elf,error),error.c_str());
    compare_draw(classic[3],draw(elf,3,Route::dialogue,true,5)); // No live frame.
    check(patch.begin_frame(9000),"wide frame");
    constexpr unsigned x0=37192,x1=37576; // Guest X=596.5, 620.5, respectively.
    for (unsigned i=0;i<classic.size();++i) {
        auto expected=classic[i];
        const auto actual=draw(elf,i,Route::dialogue,true,5);
        check(fixed_x(actual.packet[6])==x0 && fixed_x(actual.packet[8])==x1,"missing right-anchored dialogue advance XYZ");
        expected.packet[6]=(expected.packet[6]&~0xffffull)|x0;
        expected.packet[8]=(expected.packet[8]&~0xffffull)|x1;
        compare_draw(expected,actual);
    }
    compare_draw(foreign,draw(elf,3,Route::foreign_caller));
    compare_draw(clone,draw(elf,3,Route::cloned_list));
    compare_draw(wrong,draw(elf,3,Route::wrong_atlas));
    compare_draw(hidden,draw(elf,3,Route::dialogue,false));
    const auto wide=patch.finish_frame(9000);
    check(wide.aspect==DisplayAspect::hor_plus_16_9 && wide.ui_vertices==2*classic.size(),"advance frame ownership");
    check(patch.begin_frame(9001),"movie frame");
    patch.movie_packet();
    compare_draw(classic[3],draw(elf,3,Route::dialogue,true,5));
    const auto movie=patch.finish_frame(9001);
    check(movie.aspect==DisplayAspect::native_4_3 && movie.ui_vertices==0,"advance changed movie presentation");
    std::cout<<"PASS dialogue advance: retail XYZ 36960..37472 -> 37192..37576 wide; all six phases, non-X bytes and ownership controls\n";
    return 0;
} catch (const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; } }
