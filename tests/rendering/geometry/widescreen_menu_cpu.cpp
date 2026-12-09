#include "../../retail_ee_ram.hpp"
#include "at1_widescreen.hpp"
#include "ps2/memory.hpp"
#include <iostream>
#include <vector>
#include <stdexcept>
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
std::uint32_t slow_ld32(std::uint32_t) {throw std::runtime_error("out of range read");}
void slow_st32(std::uint32_t,std::uint32_t) {throw std::runtime_error("out of range write");}
}
void check(bool v) {if(!v)throw std::runtime_error("menu geometry mismatch");}
int main(int argc,char**argv) {
 using namespace ps2; using namespace ps2::at1_widescreen;
 if(argc!=2)return 2;
 // The authenticated ELF has file sections after PT_LOAD. A cold load must
 // clear the entire BSS and leave the byte beyond the segment untouched.
 auto *segment = g_ram + RetailElf::guest_base;
 std::fill_n(segment + RetailElf::initialized_size,
             RetailElf::memory_size - RetailElf::initialized_size + 1, 0x7f);
 const auto elf = fixture::load_retail_ram(argv[1]);
 check(std::equal(elf.begin() + RetailElf::file_offset,
                  elf.begin() + RetailElf::file_offset + RetailElf::initialized_size, segment));
 check(std::all_of(segment + RetailElf::initialized_size, segment + RetailElf::memory_size,
                   [](auto byte) { return byte == 0; }));
 check(segment[RetailElf::memory_size] == 0x7f);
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
 check(p.finish_frame(1).aspect==DisplayAspect::hor_plus_16_9);
 check(p.panel_xyz(bases[0],yz|28000)==(yz|28000));
 check(p.begin_frame(2));p.movie_packet();
 check(p.panel_xyz(bases[0],yz|28000)==(yz|28000));
 check(p.finish_frame(2).aspect==DisplayAspect::native_4_3);
 check(!p.begin_frame(2));
 std::cout<<"PASS: 589824 panel/text XYZ pairs, nine records, neighbors, row edges, movie/frame gates\n";
}
