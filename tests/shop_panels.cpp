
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
void scaled_sprite(Cpu&,unsigned);void strip_init(Cpu&,unsigned);void geometry_strip(Cpu&,unsigned);
void unit_0008(Cpu&c,unsigned e,unsigned d){if(e==269)strip_init(c,d);else if(e==270)strip(c,d);else throw std::runtime_error("strip endpoint");}
void unit_0005(Cpu&c,unsigned e,unsigned d){if(e==24)caps(c,d);else if(e==30)sprite_wrapper(c,d);else if(e==39)fill(c,d);else if(e==88)fill_wrapper(c,d);else if(e==99)scaled_sprite(c,d);else throw std::runtime_error("unknown leaf");}
void unit_0006(Cpu&,unsigned,unsigned){throw std::runtime_error("negative frame index");}
void cached_text(Cpu&,unsigned);void frame_init(Cpu&,unsigned);void geometry(Cpu&,unsigned);
void unit_0007(Cpu&c,unsigned e,unsigned d){if(e==185)frame_init(c,d);else if(e==188)frame(c,d);else throw std::runtime_error("unexpected frame endpoint");}
// PRODUCERS

std::vector<std::uint64_t> render(unsigned record,unsigned mode,unsigned fault=0){
 constexpr unsigned ctx=0x1c00000,buffer=0x1c01000,card=0x1b00000,sp=0x1d00000;
 constexpr unsigned g=card+2224,base=0x429510;
 const unsigned phase=mode?10:3;st16(card,phase);st16(card+2,phase);st32(card+8,card);st32(card+24,0x2dbba8);
 st32(g,base);st32(g+12,fault==1?4:5);st32(g+16,6);st32(g+20,13);st32(g+28,13);st32(g+32,5);st32(g+40,4);st32(g+44,72);
 st32(ctx,buffer);st32(ctx+48,1);std::memset(g_ram+buffer,0,16384);
 const unsigned d=base+record*48,type=ld16(d+12),offset=record>=71?48:64;
 Cpu c{};c.budget=1000000;c.r[4].w[0]=ctx;c.r[21].w[0]=d;c.r[29].w[0]=sp;
 st32(sp+2216,record>=71?0x1163f4:0x116480);st32(sp+2232,g);
 st32(sp+(record>=71?2256:2280),fault==2?0:record>=71?0x1425fc:record<6?0x1425c8:0x142658);
 st32(sp+2224+offset+64,0x14278c);st32(sp+2224+offset+96,0x2e62e4);st32(sp+2224+offset+112,phase==3?0x2dbc14:0x2dbc58);
 st32(0x56e288,0x3f800000);st32(0x56e28c,0x3f800000);st32(0x56e298,0);
 if(type==14 || type==11 || type==26){
  c.r[29].w[0]=sp+2224;c.r[5].w[0]=d;c.r[6].w[0]=(1728+20)*16;c.r[7].w[0]=(1824+30)*16;
  c.r[31].w[0]=record>=71?0x1163f4:0x116480;
  if(type==26)geometry_strip(c,0);else geometry(c,0);
  check(c.pc==(type==26?0x117e68u:0x11715cu),"original shape completion");
 } else {
  check(type==0||type==5,"icon/separator type");
  c.r[5].w[0]=ld32(d);c.r[6].w[0]=ld16(d+8);
  c.r[7].w[0]=(1728+20+ld16(d+4))*16;c.r[8].w[0]=(1824+30+ld16(d+6))*16;
  if(type==5){c.r[7].w[0]+=ld16(ld32(d)+16)*16;c.r[8].w[0]+=ld16(ld32(d)+18)*16;c.r[9].w[0]=ld32(d+16);c.r[10].w[0]=ld32(d+20);c.r[31].w[0]=0x116940;scaled_sprite(c,0);}
  else {c.r[31].w[0]=0x118b90;sprite_wrapper(c,0);}
  check(c.r[29].w[0]==sp,"original icon ABI");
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
 source_memory_revision::replace_ram(g_ram);
 struct Case{unsigned record;std::vector<std::uint64_t> original;};std::vector<Case> cases;
 for(unsigned r=0;r<77;++r){const auto t=ld16(0x429510+r*48+12);if(t!=15&&t!=20)cases.push_back({r,render(r,0)});}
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
  check(t.original.size()%10==0,"complete 80-byte sprite packets");const auto endpoints=t.original.size()/5;
  check(observed([&]{return render(t.record,0);},endpoints)==t.original,"buy source packet bytes changed");
  check(observed([&]{return render(t.record,1);},endpoints)==t.original,"sell source packet bytes changed");
  const auto type=ld16(0x429510+t.record*48+12);
  if((type==0&&t.record>=7)||type==11){
   check(observed([&]{return render(t.record,0,1);},0)==t.original,"wrong mode source packet changed");
   check(observed([&]{return render(t.record,0,2);},0)==t.original,"wrong caller source packet changed");
  }
 }
 {
  constexpr unsigned icon=7,peer_type=0x429510+76*48+12;
  const auto original=ld16(peer_type);
  check(p.begin_frame(++frame_id),"table rewrite observation frame");
  render(icon,0); // populate the cache
  st16(peer_type,0);
  render(icon,0); // a different corrupted record invalidates the entire list
  st16(peer_type,original);
  render(icon,0);
  check(p.finish_frame(frame_id).ui_vertices==4,"Shop table rewrite must invalidate cached proof in the same frame");
 }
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
 std::cout<<"PASS: original packet bytes, cached text/cache-miss observations, all 42 Shop decoration descriptors including type0/5/11/14/26, mode/caller/frame/movie guards\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
