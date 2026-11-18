// No game loop, GS, window, GDI or input. Real runtime Cpu/FPU/VU and private AOT slices.
#include "at1_widescreen.hpp"
#include "ps2/generated.hpp"
#include <array>
#include <bit>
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
std::uint8_t slow_ld8(std::uint32_t) { throw std::runtime_error("unexpected slow ld8"); }
std::uint16_t slow_ld16(std::uint32_t) { throw std::runtime_error("unexpected slow ld16"); }
std::uint32_t slow_ld32(std::uint32_t) { throw std::runtime_error("unexpected slow ld32"); }
std::uint64_t slow_ld64(std::uint32_t) { throw std::runtime_error("unexpected slow ld64"); }
void slow_ld128(std::uint32_t,Reg128&) { throw std::runtime_error("unexpected slow ld128"); }
void slow_st8(std::uint32_t,std::uint8_t) { throw std::runtime_error("unexpected slow st8"); }
void slow_st16(std::uint32_t,std::uint16_t) { throw std::runtime_error("unexpected slow st16"); }
void slow_st32(std::uint32_t,std::uint32_t) { throw std::runtime_error("unexpected slow st32"); }
void slow_st64(std::uint32_t,std::uint64_t) { throw std::runtime_error("unexpected slow st64"); }
void slow_st128(std::uint32_t,const Reg128&) { throw std::runtime_error("unexpected slow st128"); }
bool preempt(Cpu&) { throw std::runtime_error("unexpected preempt"); }
}
using namespace ps2;
using ps2::at1_widescreen::Patch;
Patch *selected_patch=nullptr;
void native_projection_3d(Cpu&);
void native_projection_2d(Cpu&);
void native_battle_side_planes(Cpu&);

void check(bool value,const char *why) { if(!value) throw std::runtime_error(why); }
std::uint32_t bits(float f) { return std::bit_cast<std::uint32_t>(f); }
void load(const std::vector<std::uint8_t> &elf) {
    std::memset(g_ram,0,sizeof g_ram);
    // Exact bound single file-backed segment; source size/hash checked in Python and module.
    std::memcpy(g_ram+0x100000,elf.data()+0x1000,9938616);
}
Cpu camera_cpu() {
    Cpu c{};c.pc=0x342450;c.budget=1000000;
    c.r[29].w[0]=0x1800000;c.r[31].w[0]=0x11111110;
    c.r[4].w[0]=0x1700000;c.vu0.vf[0].w[3]=bits(1);
    c.f[12]=bits(1); c.f[13]=bits(2);c.f[14]=bits(3);
    c.f[15]=bits(10);c.f[16]=bits(20);c.f[17]=bits(1);c.f[18]=bits(10);c.f[19]=bits(100);
    st32(0x1800000,bits(1));
    return c;
}
int main(int argc,char **argv) { try {
    check(argc==2,"ELF required");
    std::ifstream input(argv[1],std::ios::binary);
    std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(input)),{});
    check(elf.size()==9974324,"ELF read");load(elf);
    Patch disabled;Cpu c{};std::memset(&c,0xa5,sizeof c);const Cpu original=c;
    disabled.projection_3d(c);check(!disabled.replace_2d_six_words(c),"disabled six-word branch");
    check(std::memcmp(&original,&c,sizeof c)==0,"disabled Cpu byte drift");
    std::string error;auto wrong=elf;wrong[0x800000]^=1;
    auto before=std::vector<std::uint8_t>(g_ram,g_ram+kRamSize);
    check(!disabled.bind_cold_boot(wrong,error)&&!error.empty(),"full ELF hash gate");
    check(std::memcmp(before.data(),g_ram,kRamSize)==0,"hash refusal RAM mutation");
    st32(0xa78818,0);check(!disabled.bind_cold_boot(elf,error),"late witness gate");
    check(ld32(0xa77b74)==0x44800000&&ld32(0xa77b7c)==0xc4800000,"partial install on refusal");
    load(elf);Patch enabled;check(enabled.bind_cold_boot(elf,error),error.c_str());
    check(ld32(0xa77b74)==0x44400000&&ld32(0xa77b7c)==0xc4400000,"side-plane install");
    for(std::size_t i=0;i<kRamSize;++i)
        if(i<0xa77b74||i>=0xa77b78) if(i<0xa77b7c||i>=0xa77b80)
            check(before[i]==g_ram[i],"installation changed unrelated RAM");
    check(!enabled.bind_cold_boot(elf,error)&&enabled.enabled(),"rebind gate lost active state");

    // The projected marker belongs to the actor, not the viewport centre.
    Cpu marker{};
    constexpr unsigned sp=0x1fffbc0, anchor=31040;
    marker.r[29].w[0]=sp; st32(sp+24,anchor); st32(sp+120,0x1c77ec); st32(sp+192,0x1c74e8);
    check(disabled.field_marker_x(marker,anchor+416)==anchor+416,"classic marker");
    check(enabled.field_marker_x(marker,anchor+416)==anchor+416,"no active frame");
    check(enabled.begin_frame(1),"marker frame");
    check(enabled.field_marker_x(marker,anchor)==anchor &&
          enabled.field_marker_x(marker,anchor-416)==anchor-312 &&
          enabled.field_marker_x(marker,anchor+288)==anchor+216,"actor-relative marker extents");
    st32(sp+192,0); check(enabled.field_marker_x(marker,anchor-416)==anchor-416,"foreign owner");
    st32(sp+192,0x1c74e8); st32(sp+120,0);
    check(enabled.field_marker_x(marker,anchor-416)==anchor-416,"foreign producer");
    marker.r[29].w[0]=kRamSize-16;
    check(enabled.field_marker_x(marker,anchor-416)==anchor-416,"truncated marker stack");
    marker.r[29].w[0]=sp; st32(sp+120,0x1c77ec); enabled.movie_packet();
    check(enabled.field_marker_x(marker,anchor-416)==anchor-416,"movie frame");
    enabled.finish_frame(1);

    // Executable PNACH MIPS semantics, including EE FCR31 and upper GPR halves.
    std::uint32_t rng=0x76af951d;
    for(int i=0;i<4096;++i) {
        rng=rng*1664525+1013904223;c=original;c.f[24]=rng;
        Cpu expected=c;expected.r[1].sd[0]=0x3f400000;expected.f[0]=0x3f400000;
        expected.f[24]=fp::ee::mul(expected.fcr31,expected.f[24],expected.f[0]);
        enabled.projection_3d(c);check(std::memcmp(&expected,&c,sizeof c)==0,"3D six-state semantics");
        c=original;c.r[20].w[0]=0x1610000;c.f[0]=rng;expected=c;
        expected.r[1].sd[0]=0x44400000;expected.f[1]=0x44400000;
        auto x=fp::ee::mul(expected.fcr31,expected.f[0],expected.f[1]);
        expected.r[1].sd[0]=0x44800000;expected.f[1]=0x44800000;
        check(enabled.replace_2d_six_words(c),"enabled six-word branch");
        check(std::memcmp(&expected,&c,sizeof c)==0&&ld32(0x1610090)==x,"2D six-word MIPS semantics");
    }
    // The real 342450 builder + real 341f68 identity + real 341c70 VU matrix consumer.
    selected_patch=&disabled;c=camera_cpu();native_projection_3d(c);
    check(c.pc==0x11111110&&c.r[29].w[0]==0x1800000,"native 3D ABI");
    std::array<std::uint32_t,16> base{};std::memcpy(base.data(),g_ram+0x1700000,64);
    selected_patch=&enabled;c=camera_cpu();native_projection_3d(c);
    check(c.pc==0x11111110&&c.r[29].w[0]==0x1800000,"wide native 3D ABI");
    std::array<std::uint32_t,16> wide{};std::memcpy(wide.data(),g_ram+0x1700000,64);
    check(base[0]==bits(2)&&wide[0]==bits(1.5f),"native projection M00 did not expand view");
    for(int i=1;i<16;++i)check(base[i]==wide[i],"native projection non-X matrix drift");
    check(base[5]==bits(3),"native vertical M11 changed");
    // At equal normalized clipping bound, horizontal extent is now 2/1.5=4/3.
    // This is a matrix-consumer witness, not a GS screenshot or asset-completeness claim.

    for(float zoom:{0.5f,1.0f,2.0f}) {
        c={};c.budget=4567;c.pc=0x1a24e0;c.r[17].w[0]=0x1600000;c.r[20].w[0]=0x1610000;
        st32(0x16000e8,bits(zoom));selected_patch=&disabled;native_projection_2d(c);
        check(ld32(0x1610090)==bits(zoom*1024)&&ld32(0x16100a4)==bits(zoom*1024),"vanilla 2D diagonal");
        selected_patch=&enabled;native_projection_2d(c);
        check(ld32(0x1610090)==bits(zoom*768),"wide 2D X diagonal");
        check(ld32(0x16100a4)==bits(zoom*1024)&&ld32(0x16100b8)==bits(zoom*-1024),"2D Y/Z preservation");
        check(c.budget==4567&&c.pc==0x1a24e0,"2D replacement PC/budget drift");
    }
    c={};c.r[4].w[0]=0x1500000;native_battle_side_planes(c);
    check(ld32(0x1500440)==bits(768)&&ld32(0x1500450)==bits(-768),"real battle consumer stale data");
    c=original;c.r[20].w[0]=0xfffffff0;auto invalid=c;bool threw=false;
    try{enabled.replace_2d_six_words(c);}catch(const std::runtime_error&){threw=true;}
    check(threw&&std::memcmp(&c,&invalid,sizeof c)==0,"bad pointer partial mutation");
    std::cout<<"PASS exact-retail/hash/RAM gates, 4096 EE semantic cases, real 3D matrix, 3 zooms, battle data consumer; no game/GS launch\n";
    std::cout<<"3D hits="<<enabled.projection_3d_hits()<<" 2D hits="<<enabled.projection_2d_hits()<<"\n";
    return 0;
} catch(const std::exception &e) { std::cerr<<e.what()<<'\n';return 1; } }
