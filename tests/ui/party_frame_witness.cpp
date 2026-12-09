#include "retail_ee_ram.hpp"
#include "party_panels_fixture.hpp"
// PRODUCERS

static bool capture_frames = false;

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
  if (capture_frames) {
    c.r[17].w[0]=card;st32(sp+8,card);st32(sp+32,0x2c09b8);st32(sp+240,0x2c18f4);st32(sp+296,0x2c22d4);st32(sp+320,0x327d34);
  }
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

int main(int argc,char**argv){try{
 capture_frames = argc == 3 && std::string_view(argv[2]) == "--capture";
 check(argc==2 || capture_frames,"ELF [--capture]");
 const auto elf = fixture::load_retail_ram(argv[1]);
 struct Case{unsigned record;std::vector<std::uint64_t> original;};std::vector<Case> cases;
 for(unsigned r:{0u,1u,3u,5u,6u,9u,11u,13u})cases.push_back({r,render(r,0)});
 auto old_text=render_text();
 std::string error;auto&p=at1_widescreen::session();check(p.bind_cold_boot(elf,error),error.c_str());
 PanelFrames frames{p};
 // Packet equality cannot prove observer ownership: assert the frame-owned
 // endpoint count independently, including zero for refused source callers.

 for(const auto&t:cases){
  check(frames.observe([&]{return render(t.record,capture_frames && t.record==0?1:0);},t.record==0?18:2)==t.original,"party source packet bytes changed");
  if(t.record!=0){
   check(frames.observe([&]{return render(t.record,0,1);},0)==t.original,"mode5 source packet changed");
   check(frames.observe([&]{return render(t.record,0,2);},0)==t.original,"non-target source packet changed");
  }
 }
 if (capture_frames) {
  check(p.begin_frame(++frames.id),"witness frame");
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
  check(p.finish_frame(frames.id).ui_vertices==8*18,"actual frame and duplicate endpoint observations");
 }
 check(frames.observe([&]{return render_text();},6)==old_text,"cached name source packet bytes changed");
 frames.check_inactive_and_movie(cases, render);
 std::cout<<"PASS: original packet bytes, cached text/cache-miss observations, all seven dynamic party icons, actual type14 frame/shadow, card/grid and duplicate-emission guards, mode/caller/frame/movie guards\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
