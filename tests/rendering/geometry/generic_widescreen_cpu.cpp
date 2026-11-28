#include "at1_widescreen.hpp"
#include "ps2/memory.hpp"
#include <fstream>
#include <iterator>
#include <iostream>
#include <vector>
#include <stdexcept>
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
bool g_watch_on=false;
std::uint32_t g_watch_base{},g_watch_end{};
void watch_hit(std::uint32_t,std::uint32_t,const char*) {throw std::runtime_error("unexpected watch");}
std::uint16_t slow_ld16(std::uint32_t) {throw std::runtime_error("out of range read16");}
std::uint32_t slow_ld32(std::uint32_t) {throw std::runtime_error("out of range read");}
void slow_st32(std::uint32_t,std::uint32_t) {throw std::runtime_error("out of range write");}
void slow_st64(std::uint32_t,std::uint64_t) {throw std::runtime_error("out of range write64");}
}
#ifdef AT1_SOURCE_PROLOGUE
#include "numeric_source_frames.hpp"
#endif
void check(bool v) {if(!v)throw std::runtime_error("menu geometry mismatch");}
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
  st32(sp+48,0x114a70);st32(sp+80,0x118b90);st32(sp+40,icon);
  const auto sprite=ld32(icon)+20*static_cast<std::int16_t>(ld16(icon+8));
  for(unsigned x=0;x<65536;x+=19) {
   auto xyz=yz|x;check(p.panel_xyz(c,sprite,xyz)==p.text_xyz(xyz));
  }
  for(unsigned off : {40u,48u,80u}) {
   auto old=ld32(sp+off);st32(sp+off,0);check(p.panel_xyz(c,sprite,yz|28000)==(yz|28000));st32(sp+off,old);
  }
  check(p.panel_xyz(c,sprite+1,yz|28000)==(yz|28000));
  for(unsigned slot : {7u,9u}) {
   if(mode==3 && slot==9)continue;
   unsigned number=base+(slot+row*stride)*48;
#ifdef AT1_SOURCE_PROLOGUE
   Cpu actual{};actual.r[29].w[0]=sp+4352;actual.r[21].w[0]=number;
   actual.r[5].w[0]=0x180000; // source wrapper replaces r21 with the string
   source_numeric_frames(actual);
   check(p.list_number_xyz(actual,yz|28000)==p.text_xyz(yz|28000));
   check(ld32(actual.r[29].w[0]+4184)!=number); // wrong leaf saved r21 is rejected
#endif
   st32(sp+4280,number);st32(sp+4216,0x119a88);st32(sp+4224,0x11a8f4);
   st32(sp+4296,0x11ba08);st32(sp+4336,0x118248);
   for(unsigned x=0;x<65536;x+=23) {
    auto xyz=yz|x;check(p.list_number_xyz(c,xyz)==p.text_xyz(xyz));
   }
   for(unsigned off : {4280u,4216u,4224u,4296u,4336u}) {
    auto old=ld32(sp+off);st32(sp+off,0);check(p.list_number_xyz(c,yz|28000)==(yz|28000));st32(sp+off,old);
   }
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
