
#include "at1_battle_hud.hpp"
#include "at1_widescreen.hpp"
#include "ps2/generated.hpp"
#include <algorithm>
#include <array>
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
void arrow(Cpu&,unsigned);void frame(Cpu&,unsigned);void caps(Cpu&,unsigned);
void sprite_wrapper(Cpu&,unsigned);void fill(Cpu&,unsigned);void fill_wrapper(Cpu&,unsigned);
void strip(Cpu&,unsigned);void rotate_x(Cpu&,unsigned);void rotate_y(Cpu&,unsigned);
namespace ps2 {void slow_st128(std::uint32_t,const Reg128&){throw std::runtime_error("IO128");}}
void unit_0003(Cpu &c,unsigned e,unsigned){check(e==175||e==92||e==108||e==247||e==251,"state endpoint");c.pc=c.r[31].w[0];}
void unit_0004(Cpu &c,unsigned e,unsigned d){if(e==248)rotate_x(c,d);else if(e==249)rotate_y(c,d);else{check(e==290,"residency endpoint");c.pc=c.r[31].w[0];}}
void unit_0001(Cpu&,unsigned,unsigned){throw std::runtime_error("unexpected DMA flush");}
void unit_0005(Cpu&c,unsigned e,unsigned d){if(e==24)caps(c,d);else if(e==30)sprite_wrapper(c,d);else if(e==39)fill(c,d);else if(e==88)fill_wrapper(c,d);else throw std::runtime_error("unknown leaf");}
void unit_0006(Cpu&,unsigned,unsigned){throw std::runtime_error("negative frame index");}
void cached_text(Cpu&,unsigned);void frame_init(Cpu&,unsigned);void geometry(Cpu&,unsigned);
void unit_0007(Cpu&c,unsigned e,unsigned d){if(e==185)frame_init(c,d);else if(e==188)frame(c,d);else throw std::runtime_error("unexpected frame endpoint");}
// PRODUCERS

std::vector<std::uint64_t> render(unsigned record,unsigned mode,unsigned fault=0){
 constexpr unsigned ctx=0x1c00000,buffer=0x1c01000,card=0x1b00000,sp=0x1d00000;
 std::memcpy(g_ram+card+212,g_ram+0x418230,14*48);
 st8(card+13,1);st16(card+112,1);st16(card+104,fault==1?5:0);
 st32(ctx,buffer);st32(ctx+48,1);std::memset(g_ram+buffer,0,16384);
 const unsigned d=card+212+record*48,type=ld16(d+12);
 Cpu c{};c.budget=1000000;c.r[4].w[0]=ctx;c.r[21].w[0]=d;c.r[29].w[0]=sp;
 if(type==14){
  st32(0x56e288,0x3f800000);st32(0x56e28c,0x3f800000);st32(0x56e298,0);
  c.r[5].w[0]=d;c.r[6].w[0]=(1728+20)*16;c.r[7].w[0]=(1824+30)*16;
  c.r[17].w[0]=card;st32(sp+8,card);st32(sp+32,0x2c09b8);st32(sp+240,0x2c18f4);st32(sp+296,0x2c22d4);st32(sp+320,0x327d34);
  auto&p=at1_widescreen::session();if(mode)p.begin_party_capture(card-16);
  c.r[31].w[0]=0x1163f4;geometry(c,0);check(c.pc==0x11715c,"original frame completion");
  if(mode){const auto q=c.r[29].w[0]+416;check(p.consume_party_frame(card,ld32(q+4),ld32(q+8),ld32(q+12),ld32(q+16)),"complete observed nine-patch witness");Cpu seal{};seal.r[29].w[0]=sp+48;seal.r[17].w[0]=card;check(p.seal_party_card(seal),"completed card seal");check(p.consume_party_grid(card-16,1),"complete source grid");check(!p.consume_party_grid(card-16,1),"witness reused");}

 } else {
  check(type==0,"icon type");
  // The exact source descriptor frame and outer caller chain. The producer
  // wrapper/leaf below execute original prologues and packet arithmetic.
  st32(sp+2216,0x1163f4);st32(sp+2232,card);st32(sp+2256,0x2c09b8);
  st32(sp+2464,0x2c18f4);st32(sp+2520,0x2c22d4);st32(sp+2544,fault==2?0:0x327d34);
  c.r[5].w[0]=ld32(d);c.r[6].w[0]=ld16(d+8);
  c.r[7].w[0]=(1728+20+ld16(d+4))*16;c.r[8].w[0]=(1824+30+ld16(d+6))*16;
  c.r[31].w[0]=0x118b90;sprite_wrapper(c,0);check(c.pc==0x118b90&&c.r[29].w[0]==sp,"original icon ABI");
 }
 auto size=ld32(ctx)-buffer;check(size&&size<16384,"packet bounds");
 std::vector<std::uint64_t> result(size/8);std::memcpy(result.data(),g_ram+buffer,size);return result;
}

std::vector<std::uint64_t> render_text(){
 constexpr unsigned ctx=0x1c00000,buffer=0x1c01000,params=0x1c10000,cache=0x1c11000;
 std::memset(g_ram+params,0,256);std::memset(g_ram+cache,0,2200);std::memset(g_ram+buffer,0,16384);
 st32(ctx,buffer);st32(ctx+48,1);st16(params+22,18*16);st16(params+24,18*16);st16(params+174,100);st16(params+176,100);
 st16(cache+60,100);st16(cache+62,100);st32(cache+2096,3);
 for(unsigned i=0;i<3;++i){st32(cache+64+i*16,(1728+37+i*18)*16);st32(cache+68+i*16,(1824+39)*16);st32(cache+72+i*16,20+i);}
 st32(cache,128);st32(cache+4,64);st32(cache+8,32);st32(cache+12,128);
 Cpu c{};c.budget=100000;c.r[4].w[0]=ctx;c.r[5].w[0]=params;c.r[6].w[0]=cache;c.r[29].w[0]=0x1d00000;c.r[31].w[0]=0x131f84;
 cached_text(c,0);check(c.pc==0x131f84,"original cached text ABI");const auto bytes=ld32(ctx)-buffer;check(bytes==160,"three original cached glyphs");
 std::vector<std::uint64_t> out(bytes/8);std::memcpy(out.data(),g_ram+buffer,bytes);return out;
}
int main(int argc,char**argv){try{
 check(argc==2,"ELF");std::ifstream f(argv[1],std::ios::binary);std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(f)),{});
 check(elf.size()==9974324,"retail size");std::copy(elf.begin()+0x1000,elf.end(),g_ram+0x100000);
 struct Case{unsigned record;std::vector<std::uint64_t> original;};std::vector<Case> cases;
 for(unsigned r:{0u,1u,3u,5u,6u,9u,11u,13u})cases.push_back({r,render(r,0)});
 auto old_text=render_text();
 std::string error;auto&p=at1_widescreen::session();check(p.bind_cold_boot(elf,error),error.c_str());
 std::uint64_t frame_id=0;
 // Packet equality cannot prove observer ownership: assert the frame-owned
 // endpoint count independently, including zero for refused source callers.
 auto observed=[&](auto draw,std::uint64_t endpoints){
  check(p.begin_frame(++frame_id),"begin observation frame");auto result=draw();
  const auto stamp=p.finish_frame(frame_id);
  check(stamp.frame_id==frame_id&&stamp.ui_vertices==endpoints&&!stamp.movie_draws,"source endpoint observation count");
  return result;
 };
 for(const auto&t:cases){
  check(observed([&]{return render(t.record,t.record==0?1:0);},t.record==0?18:2)==t.original,"party source packet bytes changed");
  if(t.record!=0){
   check(observed([&]{return render(t.record,0,1);},0)==t.original,"mode5 source packet changed");
   check(observed([&]{return render(t.record,0,2);},0)==t.original,"non-target source packet changed");
  }
 }
 check(p.begin_frame(++frame_id),"witness frame");
 for(unsigned fault=0;fault<5;++fault){constexpr unsigned card=0x1b00000,grid=card-16,sp=0x1d00000;p.begin_party_capture(grid);render(0,0);
  check(p.consume_party_frame(card,(1728+20)*16,(1824+30)*16,192*16,94*16),"fault setup captured actual frame");
  Cpu seal{};seal.r[29].w[0]=sp+48;seal.r[17].w[0]=card;
  if(fault==1)st16(card+104,5);if(fault==2)st16(card+212+48+12,25);if(fault==3)st32(sp+240,0);if(fault==4)seal.r[17].w[0]+=5360;
  if(fault)check(!p.seal_party_card(seal),"changed/unrelated source card seal admitted");
  check(!p.consume_party_grid(grid,1),"unsealed/invalid grid admitted");}
 // Independent adversarial extension: duplicate actual packet emissions must
 // poison the whole grid instead of accepting the last matching endpoint pair.
 {constexpr unsigned card=0x1b00000,grid=card-16;
  p.begin_party_capture(grid);render(0,0);render(0,0);
  check(!p.consume_party_frame(card,(1728+20)*16,(1824+30)*16,192*16,94*16),"duplicate actual endpoints admitted");
  render(0,0);check(!p.consume_party_frame(card,(1728+20)*16,(1824+30)*16,192*16,94*16),"failed capture recovered without begin");
  check(!p.consume_party_grid(grid,1),"poisoned grid admitted");
 }
 check(p.finish_frame(frame_id).ui_vertices==8*18,"actual frame and duplicate endpoint observations");
 check(observed([&]{return render_text();},6)==old_text,"cached name source packet bytes changed");
 Cpu fallback{};fallback.r[29].w[0]=0x1d00000;st32(0x1d00000+48,0x1320ac);fallback.r[18].w[0]=0x58ded0;fallback.r[19].w[0]=0x58dee0;
 Reg128 xyz{};xyz.w[0]=(1728+37)*16;xyz.w[1]=(1824+39)*16;xyz.w[2]=123;xyz.w[3]=456;
 fallback.r[14].w[0]=0x1c00ff0;fallback.r[15]=xyz;st128(0x1c01000,xyz);
 auto cache_miss=[&]{
  std::array<std::uint8_t,sizeof(Cpu)> before{};std::memcpy(before.data(),&fallback,sizeof(fallback));
  std::array<std::uint8_t,64> stack{};std::memcpy(stack.data(),g_ram+0x1d00000,stack.size());
  p.observe_text_cache_miss(fallback);
  check(!std::memcmp(before.data(),&fallback,sizeof(fallback)),"cache-miss observer changed source CPU");
  check(!std::memcmp(stack.data(),g_ram+0x1d00000,stack.size()),"cache-miss observer changed source stack");
  check(!std::memcmp(g_ram+0x1c01000,&xyz,sizeof(xyz)),"cache-miss observer changed packed XYZ");
  return 0;
 };
 observed(cache_miss,1);st32(0x1d00000+48,0);observed(cache_miss,0);
 check(p.text_xyz((1728+37)*16)==(1728+37)*16,"inactive host layout observation admitted");
 for(const auto&t:cases)check(render(t.record,0)==t.original,"inactive source packet changed");
 check(p.begin_frame(++frame_id),"movie frame");p.movie_packet();
 for(const auto&t:cases)check(render(t.record,0)==t.original,"movie source packet changed");
 const auto movie=p.finish_frame(frame_id);
 check(movie.frame_id==frame_id&&movie.movie_draws==1&&!movie.ui_vertices&&movie.aspect==at1_widescreen::DisplayAspect::native_4_3,"movie refused UI observation");
 std::cout<<"PASS: original packet bytes, cached text/cache-miss observations, all seven dynamic party icons, actual type14 frame/shadow, card/grid and duplicate-emission guards, mode/caller/frame/movie guards\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
