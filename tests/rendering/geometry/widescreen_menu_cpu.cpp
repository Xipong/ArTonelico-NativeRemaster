#include "../../retail_ee_ram.hpp"
#include "at1_widescreen.hpp"
#include "at1_presented_geometry.hpp"
#include "ps2/memory.hpp"
#include <iostream>
#include <vector>
#include <stdexcept>
#include <source_location>
#include "../../fixtures/ee_ram_only.hpp"
void check(bool v,std::source_location at=std::source_location::current()) {if(!v)throw std::runtime_error("menu geometry mismatch at line "+std::to_string(at.line()));}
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
 // Production glyph leaf: exact same source transform as the plate and
 // the presented, left-docked hit rectangle, not an independent caption fit.
 namespace source = ::at1::ui_coordinates::source;
 namespace pg = ::at1::presented_geometry;
 constexpr unsigned sp=0x1c00000,widget=sp+48+2160,menu=widget+2224+48+16+96;
 Cpu c{};
 c.r[29].d[0]=sp;c.r[16].d[0]=sp+48;c.r[17].d[0]=widget+464;c.r[21].d[0]=0x417cc0;
 st64(sp+32,0x1324e0);st64(widget-16,0x117640);
 st32(widget+2216,0x1163f4);st32(widget+2256,0x11907c);st32(widget+2272,0x2bedf4);
 st32(menu-8,0x2bf688);st32(menu,0x417c30);st32(menu+4,34);st32(menu+8,50);
 auto rows=std::make_shared<pg::Source>();
 rows->count=1;rows->left_docked=true;rows->actions=std::make_shared<int>(1);
 rows->bounds[0]={34,50,224,75};
 for(float scale:{1.f,0.75f,0.56f}) {
  ::at1::camera::publish_x_scale(scale);
  const auto receipt=pg::project(rows,1,scale);
  check(bool(receipt));
  const auto dx16=p.field_menu_text_dx16(c);
  check(dx16==source::left_dock_delta(scale)*16);
  const auto projected=source::wide_x(34+double(dx16)/16,source::Anchor::center,scale);
  check(std::abs(receipt->bounds[0].left/65536*640-projected)<1e-4);
  // One source menu title pad: offset 10 remains 10 at 4:3 and 16:9.
  const auto ink=source::wide_x(44+double(dx16)/16,source::Anchor::center,scale);
  check(std::abs((ink-projected)-10*scale)<1e-4);
 }
 ::at1::camera::publish_x_scale(0.75f);
 for(const auto addr:{sp+32,widget-16,widget+2216,widget+2256,widget+2272,menu-8,menu,menu+4,menu+8,0x417cc0u}) {
  const auto word=ld32(addr);st32(addr,word^1);
  check(p.field_menu_text_dx16(c)==0);
  st32(addr,word);
 }
 auto foreign=c;foreign.r[21].d[0]+=48;check(p.field_menu_text_dx16(foreign)==0);
 foreign=c;foreign.r[17].d[0]+=16;check(p.field_menu_text_dx16(foreign)==0);
 foreign=c;foreign.r[16].d[0]+=16;check(p.field_menu_text_dx16(foreign)==0);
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
 check(p.field_menu_text_dx16(c)==0); // active frame, but authored movie owns it
 check(p.panel_xyz(bases[0],yz|28000)==(yz|28000));
 check(p.finish_frame(2).aspect==DisplayAspect::native_4_3);
 check(p.field_menu_text_dx16(c)==0);
 check(!p.begin_frame(2));
 std::cout<<"PASS: 589824 panel/text XYZ pairs, nine records, neighbors, row edges, movie/frame gates\n";
}
