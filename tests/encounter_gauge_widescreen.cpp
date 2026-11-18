// The Python driver appends the authenticated generated draw/packet slices.
#include "at1_widescreen.hpp"
#include "ps2/fpu.hpp"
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
void breakpoint(Cpu&,std::uint32_t) { throw std::runtime_error("unexpected breakpoint"); }
}
using namespace ps2;
using namespace ps2::at1_widescreen;
void unit_0005(Cpu&,unsigned,unsigned);
void unit_0006(Cpu&,unsigned,unsigned);
void unit_0007(Cpu&,unsigned,unsigned);
void unit_000D(Cpu&,unsigned,unsigned);
void unit_000F(Cpu&,unsigned,unsigned);
void unit_0032(Cpu&,unsigned,unsigned);

void check(bool ok,const char *message) { if (!ok) throw std::runtime_error(message); }
// Seed the already-uploaded texture/state boundary; do not simulate the GS.
void unit_0003(Cpu &c,unsigned entry,unsigned) {
    check(entry==175,"unexpected texture state call");
    c.pc=c.r[31].w[0];
}
void unit_0001(Cpu&,unsigned,unsigned) { throw std::runtime_error("unexpected DMA flush"); }
void unit_0004(Cpu&,unsigned,unsigned) { throw std::runtime_error("unexpected texture upload"); }
void unit_0011(Cpu&,unsigned,unsigned) { throw std::runtime_error("unexpected animation sound"); }

namespace {
constexpr unsigned kList=0x42d470,kFill=0x415c60,kTexture=0xae08e0;
constexpr unsigned kSp=0x1e00000,kContext=0x1700000,kBuffer=0x1800000,kWidget=0x1900000,kClone=0x1910000;
constexpr unsigned kReturn=0x11111110;
constexpr std::uint64_t kTex0=2307398293664116544ull; // Draws 614–616 in retained field capture.
using SpritePacket=std::array<std::uint64_t,10>;
using Packets=std::vector<SpritePacket>;

enum class Route { retail, foreign_caller, cloned_list, wrong_sprite };

Packets draw(const std::vector<std::uint8_t> &elf,unsigned percent,Route route=Route::retail) {
    // Restore the mutable retail fill and descriptor, not synthetic packets.
    std::memcpy(g_ram+kList,elf.data()+kList-0xff000,4*48);
    std::memcpy(g_ram+kFill,elf.data()+kFill-0xff000,20);
    std::memset(g_ram+kWidget,0,96);
    st32(kContext,kBuffer);
    st32(kContext+48,0);
    st64(kTexture+32,kTex0);
    st32(0xc265dc,128); // Native RGBAQ alpha multiplier (unity).
    st64(0xa7a778,0x80808080);
    st32(0xa7a798,0);

    Cpu c{};
    c.budget=1000000;
    c.r[4].w[0]=kContext;
    c.r[28].w[0]=kWidget; // Context flags read relative to gp stay zero in this fixture.
    c.r[29].w[0]=kSp;
    c.r[31].w[0]=kReturn;
    if (route==Route::retail) {
        st32(kWidget+4,1728*16);
        st32(kWidget+8,1824*16);
        st16(kWidget+36,1);
        st16(kWidget+82,220);
        st16(kWidget+84,180);
        st8(kWidget+87,percent);
        st8(kWidget+89,percent);
        st8(kWidget+88,1);
        st8(kWidget+90,1);
        c.r[5].w[0]=kWidget;
        unit_0032(c,270,0); // Retail update and draw: 1CAD24, then its real 1CAE50 call.
    } else {
        c.r[5].w[0]=kList;
        if (route==Route::cloned_list) {
            std::memcpy(g_ram+kClone,g_ram+kList,4*48);
            c.r[5].w[0]=kClone;
        }
        if (route==Route::wrong_sprite) st32(kList,0x415c60); // A gauge sprite, wrong descriptor pairing.
        if (route!=Route::foreign_caller) c.r[31].w[0]=0x1cae58;
        unit_0006(c,77,0); // Same native list and producer, with one ownership condition removed.
    }
    const auto return_pc=route==Route::cloned_list || route==Route::wrong_sprite ? 0x1cae58u : kReturn;
    check(c.pc==return_pc && c.r[29].w[0]==kSp,"native draw return/stack ABI");
    const auto size=ld32(kContext)-kBuffer;
    check(size==(route==Route::retail && percent==0 ? 2u : 3u)*sizeof(SpritePacket),"native packet count");
    Packets packets(size/sizeof(SpritePacket));
    std::memcpy(packets.data(),g_ram+kBuffer,size);
    return packets;
}

unsigned x(unsigned native_x) { return (1728+native_x)*16; }
unsigned y(unsigned native_y) { return (1824+native_y)*16; }
unsigned u(unsigned texel) { return texel*16+8; }
unsigned low(std::uint64_t word) { return word&65535; }

void retail_sprite(const SpritePacket &p,unsigned left,unsigned right,unsigned top,unsigned bottom,
                   unsigned u0,unsigned u1,unsigned v0,unsigned v1) {
    check(p[2]==342 && p[3]==kTex0,"native sprite PRIM/TEX0");
    check(p[6]==(x(left)|(std::uint64_t(y(top))<<16)) &&
          p[8]==(x(right)|(std::uint64_t(y(bottom))<<16)),"native positions disagree with field capture");
    check(p[5]==(u(u0)|(u(v0)<<16)) && p[7]==(u(u1)|(u(v1)<<16)),"native UVs disagree with field capture");
}

void compare(Packets expected,const Packets &actual,unsigned skip=0) {
    for (unsigned i=skip;i<expected.size();++i) for (unsigned lane:{6u,8u}) {
        auto &word=expected[i][lane];
        const auto fixed=x(640)-(x(640)-low(word))*3/4;
        check(i<actual.size() && low(actual[i][lane])==fixed,"missing right-anchored gauge XYZ");
        word=(word&~65535ull)|fixed;
    }
    check(expected==actual,"gauge changed a non-X packet byte or unrelated sprite");
}
}

int main(int argc,char **argv) { try {
    check(argc==2,"expected retail ELF path");
    std::ifstream input(argv[1],std::ios::binary);
    std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(input)),{});
    check(elf.size()==9974324,"retail ELF size");
    std::memcpy(g_ram+0x100000,elf.data()+0x1000,9938616);
    auto &patch=session();
    constexpr std::array<unsigned,4> fills{100,61,1,0};
    std::array<Packets,fills.size()> stock;
    for (unsigned i=0;i<fills.size();++i) {
        stock[i]=draw(elf,fills[i]); // Classic: widescreen unbound.
        const unsigned fill=fills[i]*130/100;
        retail_sprite(stock[i].front(),457,587,399,413,0,130,0,14);
        if (fill) retail_sprite(stock[i][1],587-fill,587,399,413,130-fill,130,0,14);
        retail_sprite(stock[i].back(),436,640,334,448,52,256,14,128);
    }
    check(stock[0][0][4]==0x80000000 && stock[0][2][4]==0x80808080,"backing and frame RGBA");
    const auto foreign=draw(elf,100,Route::foreign_caller),clone=draw(elf,100,Route::cloned_list);
    const auto wrong=draw(elf,100,Route::wrong_sprite);
    std::string error;
    check(patch.bind_cold_boot(elf,error),error.c_str());
    check(draw(elf,100)==stock[0],"unframed draw must stay classic");
    std::uint64_t frame=0;
    for (unsigned i=0;i<fills.size();++i) {
        check(patch.begin_frame(++frame),"wide frame");
        compare(stock[i],draw(elf,fills[i]));
        const auto stamp=patch.finish_frame(frame);
        check(stamp.aspect==DisplayAspect::hor_plus_16_9 && stamp.ui_vertices==stock[i].size()*2,"wide ownership/count");
    }
    check(patch.begin_frame(++frame),"foreign controls frame");
    check(draw(elf,100,Route::foreign_caller)==foreign,"foreign caller admitted");
    check(draw(elf,100,Route::cloned_list)==clone,"copied list admitted");
    compare(wrong,draw(elf,100,Route::wrong_sprite),1);
    check(patch.finish_frame(frame).ui_vertices==4,"wrong resource pairing admitted");
    check(patch.begin_frame(++frame),"movie frame");
    patch.movie_packet();
    check(draw(elf,100)==stock[0],"movie must stay classic");
    const auto movie=patch.finish_frame(frame);
    check(movie.aspect==DisplayAspect::native_4_3 && movie.ui_vertices==0,"movie presentation changed");
    std::cout<<"PASS retail encounter gauge: full/partial/minimum/empty, right edge and width, unchanged non-X bytes, classic and foreign refusals\n";
    return 0;
} catch (const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; } }
