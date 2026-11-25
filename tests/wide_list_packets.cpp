
#include "at1_battle_hud.hpp"
#include "at1_widescreen.hpp"
#include "ps2/generated.hpp"
#include <algorithm>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{};
alignas(16) std::uint8_t g_spr[kScratchpadSize]{};
bool g_watch_on=false;std::uint32_t g_watch_base=0,g_watch_end=0;
void watch_hit(std::uint32_t,std::uint32_t,const char*) {throw std::runtime_error("watch");}
#define LOAD(N,T) T slow_ld##N(std::uint32_t) {throw std::runtime_error("unexpected IO load");}
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
#define STORE(N,T) void slow_st##N(std::uint32_t,T) {throw std::runtime_error("unexpected IO store");}
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
bool preempt(Cpu&) {throw std::runtime_error("unexpected preemption in bounded slice");}
void breakpoint(Cpu&,std::uint32_t) {throw std::runtime_error("unexpected EE breakpoint");}
}
using namespace ps2;
void check(bool v,const char*s){if(!v)throw std::runtime_error(s);}
void caps(Cpu&,unsigned);void fill(Cpu&,unsigned);void strip(Cpu&,unsigned);
unsigned clips=0;
void unit_0003(Cpu &c,unsigned e,unsigned){
 if(e==251)++clips;
 check(e==251||e==247||e==175||e==92||e==108,"unexpected state producer");c.pc=c.r[31].w[0];
}
void unit_0004(Cpu &c,unsigned e,unsigned){check(e==290,"texture residency");c.pc=c.r[31].w[0];}
void unit_0001(Cpu&,unsigned,unsigned){throw std::runtime_error("unexpected DMA flush");}
void unit_0005(Cpu &c,unsigned e,unsigned d){if(e==24)caps(c,d);else if(e==39)fill(c,d);else throw std::runtime_error("unknown packet leaf");}
// PRODUCERS
std::vector<std::uint64_t> render(unsigned atlas,int x,int y){
 constexpr unsigned ctx=0x1c00000,buffer=0x1c01000,params=0x1c02000;
 st32(ctx,buffer);st32(ctx+48,1);std::memset(g_ram+buffer,0,1024);
 st32(params,(1728+x)*16);st32(params+4,(1824+y)*16);st32(params+8,273*16);
 st16(params+20,0);st32(params+24,atlas);st32(params+28,5);clips=0;
 Cpu c{};c.budget=100000;c.r[4].w[0]=ctx;c.r[5].w[0]=params;c.r[29].w[0]=0x1d00000;c.r[31].w[0]=0x123456;
 at1_widescreen::session().begin_list_capture();
 strip(c,0);check(c.pc==0x123456&&c.r[29].w[0]==0x1d00000,"producer ABI");
 check(clips==0,"settled stretched row changes scissor");
 auto size=ld32(ctx)-buffer;check(size==240,"three cap/fill/cap packets");
 std::vector<std::uint64_t> out(size/8);std::memcpy(out.data(),g_ram+buffer,size);return out;
}
int main(int argc,char**argv){try{
 check(argc==2,"ELF");std::ifstream f(argv[1],std::ios::binary);std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(f)),{});
 check(elf.size()==9974324,"retail size");std::copy(elf.begin()+0x1000,elf.end(),g_ram+0x100000);
 std::vector<std::vector<std::uint64_t>> normal;
 for(auto atlas:{0x411480u,0x4114d0u,0x411520u})for(int x:{0,17,300,367})for(int y:{0,42,258,428})normal.push_back(render(atlas,x,y));
 std::string error;auto&p=at1_widescreen::session();check(p.bind_cold_boot(elf,error),error.c_str());check(p.begin_frame(1),"frame");unsigned n=0;
 for(auto atlas:{0x411480u,0x4114d0u,0x411520u})for(int x:{0,17,300,367})for(int y:{0,42,258,428}){
  auto now=render(atlas,x,y),old=normal[n++];
  check(p.consume_list_row(atlas,(1728+x)*16,(1824+y)*16,273*16,20*16),"actual row witness");
  check(!p.consume_list_row(atlas,(1728+x)*16,(1824+y)*16,273*16,20*16),"duplicate witness");
  // The AOT writer preserves the original GIF bytes. Only its native
  // observation is projected; consume_list_row above checks all six exact
  // projected endpoints before a corresponding pointer image can be used.
  check(now==old,"native witness changed the original cap/fill GIF stream");
  check((old[6]&65535)==unsigned((1728+x)*16),"actual left");check((old[28]&65535)==unsigned((1728+x+273)*16),"actual right");
 }
 render(0x411480,17,42);
 check(!p.consume_list_row(0x411480,(1728+18)*16,(1824+42)*16,273*16,320),"wrong row accepted");
 check(!p.consume_list_row(0x411480,(1728+17)*16,(1824+42)*16,273*16,320),"rejected draw reused");
 render(0x411480,17,42);render(0x411480,17,66);
 check(!p.consume_list_row(0x411480,(1728+17)*16,(1824+42)*16,273*16,320),"overlapping later row reused old bounds");
 p.begin_list_capture();Cpu incomplete{};
 p.panel_xyz(incomplete,0x411480,(std::uint64_t((1824+42)*16)<<16)|((1728+17)*16));
 check(!p.consume_list_row(0x411480,(1728+17)*16,(1824+42)*16,273*16,320),"partial packet accepted");
 render(0x411480,17,42);p.finish_frame(1);
 check(!p.consume_list_row(0x411480,(1728+17)*16,(1824+42)*16,273*16,320),"sealed frame witness leaked");
 check(p.begin_frame(2),"second frame");render(0x411480,17,42);check(p.begin_frame(3),"third frame");
 check(!p.consume_list_row(0x411480,(1728+17)*16,(1824+42)*16,273*16,320),"old frame witness leaked");
 render(0x411480,17,42);p.movie_packet();
 check(!p.consume_list_row(0x411480,(1728+17)*16,(1824+42)*16,273*16,320),"mixed movie witness accepted");
 std::cout<<"PASS: 48 actual cap/fill/cap rows, original GIF bytes, six projected endpoints, frame bounds, no local scissor on admitted flags5\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
