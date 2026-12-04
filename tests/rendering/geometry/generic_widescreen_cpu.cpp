#include "at1_widescreen.hpp"
#include "units.hpp"
#include <cstring>
#include <fstream>
#include <iterator>
#include <iostream>
#include <vector>
#include <stdexcept>
#include <source_location>
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
std::uint8_t slow_ld8(std::uint32_t) {throw std::runtime_error("out of range read8");}
std::uint64_t slow_ld64(std::uint32_t) {throw std::runtime_error("out of range read64");}
void slow_st16(std::uint32_t,std::uint16_t) {throw std::runtime_error("out of range write16");}
std::uint16_t slow_ld16(std::uint32_t) {throw std::runtime_error("out of range read16");}
std::uint32_t slow_ld32(std::uint32_t) {throw std::runtime_error("out of range read");}
void slow_st32(std::uint32_t,std::uint32_t) {throw std::runtime_error("out of range write");}
void slow_st64(std::uint32_t,std::uint64_t) {throw std::runtime_error("out of range write64");}
}
void check(bool ok, std::source_location at = std::source_location::current()) {
    if (!ok) throw std::runtime_error("menu geometry mismatch at line " + std::to_string(at.line()));
}

namespace {
using namespace ps2;
constexpr unsigned stack = 0x1800000;
void run_block(Cpu &c) {
    // The translator returns to its dispatcher at guest call boundaries at this depth.
    if (c.pc >= 0x114000 && c.pc < 0x118000)
        gen::unit_0005(c, gen::entries_0005[(c.pc-0x114000)/4], kMaxDepth);
    else if (c.pc >= 0x118000 && c.pc < 0x11c000)
        gen::unit_0006(c, gen::entries_0006[(c.pc-0x118000)/4], kMaxDepth);
    else
        throw std::runtime_error("unexpected guest routine " + std::to_string(c.pc));
}

Cpu number_draw(unsigned record) {
    Cpu c{};
    c.budget = 100000;
    c.r[21].w[0] = record;
    c.r[29].w[0] = stack;
    c.pc = 0x117648; // type 20 initializes the text parameters
    run_block(c);
    constexpr unsigned params = stack + 1424, digits = 0x1600000;
    st32(params, digits);
    std::memcpy(g_ram + digits, "77", 3);
    st16(params + 22, 200);  // right-hand edge
    c.r[5].w[0] = params;
    c.pc = 0x118240; // call into the draw selected by those same parameters
    for (unsigned calls = 0; calls < 40; ++calls) {
        if (c.pc == 0x119a94) {
            // The retail font gives each '7' an advance of 11 pixels.
            check(c.r[6].w[0] == 178);
            run_block(c); // enter the actual glyph frame for the widescreen consumer
            return c;
        }
        switch (c.pc) {
        case 0x10ecdc: // GS setup
        case 0x113700: case 0x113758: case 0x113764: // text colour and scale state
            c.pc = c.r[31].w[0];
            break;
        case 0x3d7064: // libc strlen
            c.r[2].w[0] = std::strlen(reinterpret_cast<const char *>(g_ram + c.r[4].w[0]));
            c.pc = c.r[31].w[0];
            break;
        default:
            run_block(c);
        }
    }
    throw std::runtime_error("numeric list never reached its glyph");
}

Cpu icon_draw(unsigned record) {
    Cpu c{};
    c.budget = 100000;
    c.r[21].w[0] = record;
    c.r[29].w[0] = stack;
    c.pc = 0x118b58;  // list descriptor -> sprite wrapper -> packet author
    run_block(c);
    run_block(c);
    run_block(c);
    check(c.pc == 0x10d954 || c.pc == 0x10cbd4 || c.pc == 0x113df8);
    return c; // the first graphics-state call occurs inside the packet author
}
}

int main(int argc,char**argv) {
 using namespace ps2; using namespace ps2::at1_widescreen;
 if(argc!=2)return 2;
 std::ifstream f(argv[1],std::ios::binary);
 std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(f)),{});
 check(elf.size()==9974324);
 // Exact retail file-backed PT_LOAD, also independently checked by bind.
 std::copy(elf.begin()+0x1000,elf.end(),g_ram+0x100000);
 Patch p; std::string error;
 constexpr std::uint32_t bases[]{0x412220,0x412270,0x4122c0};
 constexpr std::uint64_t yz=0x123456787a000000ull;
 check(p.panel_xyz(bases[0],yz|28000)==(yz|28000));
 check(p.bind_cold_boot(elf,error));
 check(p.panel_xyz(bases[0],yz|28000)==(yz|28000));
 check(p.begin_frame(1));
 // Entire 16-bit fixed-point X domain: cap/fill/right-cap all align exactly
 // with text, including subpixel rounding; Y/Z bits remain untouched.
 for(auto base:bases) for(unsigned part=0;part<3;++part)
  for(unsigned x=0;x<65536;++x) {
   auto xyz=yz|x, result=p.panel_xyz(base+20*part,xyz);
   check(result==p.text_xyz(xyz));
   check(result==(yz|((3*x+32768)/4)));
  }
 for(auto base:bases) for(unsigned off=0;off<80;++off)
  if(off%20 || off>40) check(p.panel_xyz(base+off,yz|28000)==(yz|28000));
 for(unsigned row=0;row<8;++row) {
  const unsigned left=(1728+34)*16,right=(1728+224)*16;
  const auto y=std::uint64_t((1824+50+26*row)*16)<<16;
  check((p.panel_xyz(bases[0],y|left)&65535)==(1728+105)*16+8);
  check((p.panel_xyz(bases[1],y|right)&65535)==(1728+248)*16);
 }
 // Every generic decorative family and every live descriptor slot.
 Cpu c{};constexpr unsigned sp=0x1800000;c.r[29].w[0]=sp;
 constexpr std::uint32_t groups[]{0x411020,0x411480,0x4114d0,0x411520,0x411890,0x4118e0};
 for(auto base:groups) for(unsigned part=0;part<(base==0x411020?10u:3u);++part)
  for(unsigned x=0;x<65536;x+=17) {
   auto xyz=yz|x;check(p.panel_xyz(c,base+20*part,xyz)==p.text_xyz(xyz));
   check(p.panel_xyz(base+20*part,xyz)==xyz); // old generated units stay unchanged
  }
 check(p.panel_xyz(c,0x41207c,yz|28000)==p.text_xyz(yz|28000));
 check(p.panel_xyz(0x40ce90,yz|28000)==(yz|28000)); // never global digits
 for(unsigned mode : {3u,4u}) for(unsigned row=0;row<10;++row) {
  unsigned base=mode==3?0x4207b0:0x41f070, stride=mode==3?4:5;
  unsigned icon=base+(8+row*stride)*48;
  const auto icon_cpu = icon_draw(icon);
  const auto sprite = icon_cpu.r[17].w[0];
  for(unsigned x=0;x<65536;x+=19) {
   auto xyz=yz|x;check(p.panel_xyz(icon_cpu,sprite,xyz)==p.text_xyz(xyz));
  }
  check(p.panel_xyz(c,sprite,yz|28000)==(yz|28000));
  check(p.panel_xyz(icon_cpu,sprite+1,yz|28000)==(yz|28000));
  for(unsigned slot : {7u,9u}) {
   if(mode==3 && slot==9)continue;
   const auto number_cpu = number_draw(base+(slot+row*stride)*48);
   for(unsigned x=0;x<65536;x+=23) {
    auto xyz=yz|x;check(p.list_number_xyz(number_cpu,xyz)==p.text_xyz(xyz));
   }
   // The icon slot also passes through the font, but its digits stay native.
   const auto other = number_draw(icon);
   check(p.list_number_xyz(other,yz|28000)==(yz|28000));
  }
 }
 for(unsigned bad : {0u,sp+1,0xfffffff0u,kRamSize-16}) {
  c.r[29].w[0]=bad;check(p.list_number_xyz(c,yz|28000)==(yz|28000));
  check(p.panel_xyz(c,0x412ad0,yz|28000)==(yz|28000));
 }
 c.r[29].w[0]=sp;
 check(p.finish_frame(1).aspect==DisplayAspect::hor_plus_16_9);
 check(p.panel_xyz(bases[0],yz|28000)==(yz|28000));
 check(p.begin_frame(2));p.movie_packet();
 check(p.panel_xyz(bases[0],yz|28000)==(yz|28000));
 check(p.finish_frame(2).aspect==DisplayAspect::native_4_3);
 check(!p.begin_frame(2));
 std::cout<<"PASS: generic frame/scroll/highlight/icon/number geometry + caller/stack refusal + movie/frame gates\n";
}
