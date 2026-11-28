#include "at1_native_music.hpp"
#include "ps2/memory.hpp"
#include <cassert>
#include <cstring>
#include <sstream>
#include <iostream>
#include <vector>
namespace ps2 {bool g_watch_on=false;alignas(16) std::uint8_t g_ram[kRamSize]{};std::uint8_t g_spr[kScratchpadSize]{};}
using namespace ps2;using namespace ps2::at1_native_music;
void w(uint32_t p,uint32_t v){std::memcpy(g_ram+p,&v,4);}
void start(Cpu&c,uint32_t h=0x1000){w(h+4,h+0x100);w(h+0x104,h+0x200);w(h+0x208,h+0x400);w(h+0x200+124,h+0x100);g_ram[h+1]=1;
 c.r[4].w[0]=h;c.r[5].w[0]=0;c.r[6].w[0]=17;loop_capture_observe(c,0x3aa378);
 c.r[31].w[0]=0x3aa408;loop_capture_observe(c,0x3a7968);
 c.r[16].w[0]=h;c.r[17].w[0]=0;c.r[18].w[0]=17;loop_capture_observe(c,0x3aa4a8);
}
void capture_dispatch(){
 struct Expected{std::uint32_t pc,owner;unsigned reg;bool sample,arm,preserve;};
 constexpr Expected points[]{
  {0x399688,0x1200,16,true,false,false},{0x3a1608,0x1100,19,false,true,false},
  {0x3a1d44,0x1100,18,true,false,false},{0x3aa980,0x1000,4,false,false,true},
  {0x3aaa08,0x1000,18,false,true,false},{0x3aaa38,0x1000,4,false,false,true},
  {0x3aaba0,0x1000,17,false,false,false},{0x3aabb0,0x1000,17,false,true,false},
 };
 const auto prepare=[](const Expected &point){
  assert(configure_loop_capture(retail_sha256,true));
  Cpu c{};start(c);
  // A different valid-looking value in the other candidate registers must not
  // select an owner. Only the source point's real ABI register may do so.
  for(unsigned reg:{4u,16u,17u,18u,19u})c.r[reg].w[0]=0x7000;
  c.r[29].w[0]=0x8000;w(0x8000,0x9000);w(0x8004,64);c.r[17].w[0]=64;g_ram[0x9012]=3;
  c.r[point.reg].w[0]=point.owner;
  return c;
 };
 for(const auto &point:points){
  auto c=prepare(point);
  const auto before=c;
  const std::vector<std::uint8_t> memory(g_ram,g_ram+kRamSize);
  for(const auto unknown:{0u,point.pc-4,point.pc+4,0xFFFFFFFFu})loop_capture_observe(c,unknown);
  assert(loop_capture_stats().observed==0);
  c.r[point.reg].w[0]=0;loop_capture_observe(c,point.pc);
  c.r[point.reg].w[0]=0x7000;loop_capture_observe(c,point.pc);
  assert(loop_capture_stats().observed==0);
  c=before;loop_capture_observe(c,point.pc);
  assert(!std::memcmp(&before,&c,sizeof c)&&!std::memcmp(memory.data(),g_ram,kRamSize));
  assert(loop_capture_events().size()==1);
  const auto &event=loop_capture_events()[0];
  assert(event.pc==point.pc&&event.h==0x1000&&event.t==0x1100&&event.d==0x1200&&event.j==0x1400);
  assert(event.header_bytes==(point.pc==0x3a1608?64u:0u));
  // Both sample PCs share the bounded sample reserve. Other points consume
  // control slots and must never evict sample records as if they were polls.
  for(unsigned i=1;i<130;++i)loop_capture_observe(c,point.pc);
  assert(loop_capture_stats().retained==128);
  assert(loop_capture_stats().evicted==(point.sample?2u:0u));
  assert(loop_capture_stats().dropped==(point.sample?0u:2u));

  c=prepare(point);loop_capture_observe(c,point.pc);c.r[16].w[0]=0x1200;
  for(unsigned i=0;i<5;++i){
   loop_capture_observe(c,0x399688);
   assert(loop_capture_events().back().reason==((point.arm&&i<4)?5u:0u));
  }
  c=prepare(point);c.r[16].w[0]=0x1200;
  loop_capture_observe(c,0x399688);loop_capture_observe(c,0x399688);
  c.r[point.reg].w[0]=point.owner;loop_capture_observe(c,point.pc);
  assert(loop_capture_events()[0].reason==(point.preserve?5u:0u));
  assert(loop_capture_events()[1].reason==(point.preserve?5u:0u));
 }
}
int main(){capture_dispatch();Cpu c{};assert(!configure_loop_capture("bad",true));c.r[4].w[0]=0xffffffff;loop_capture_observe(c,0x3aa378);assert(loop_capture_stats().observed==0);
 assert(configure_loop_capture(retail_sha256,true));start(c);
 c.r[29].w[0]=0x8000;w(0x8000,0x9000);w(0x8004,64);c.r[17].w[0]=64;g_ram[0x9012]=3;
 c.r[19].w[0]=0x1100;const auto before=c;std::vector<std::uint8_t> ram_before(g_ram,g_ram+kRamSize);loop_capture_observe(c,0x3a1608);assert(std::memcmp(&before,&c,sizeof c)==0);assert(std::memcmp(ram_before.data(),g_ram,kRamSize)==0);assert(loop_capture_events().size()==1);
 assert(loop_capture_events()[0].header_bytes==64&&loop_capture_events()[0].header_version==3&&loop_capture_events()[0].header_hash);
 assert(loop_capture_events()[0].reason==0);assert(loop_capture_events()[0].member==17);
 c.r[16].w[0]=0x1200;for(int i=0;i<10000;++i)loop_capture_observe(c,0x399688);
 assert(loop_capture_stats().retained==133);assert(loop_capture_stats().evicted==9868);
 c.r[4].w[0]=0x1000;loop_capture_observe(c,0x3aa980);assert(loop_capture_stats().retained==134);
 assert(loop_capture_events()[133].pc==0x3aa980);
 std::ostringstream ordered;write_loop_capture_json(ordered);const auto text=ordered.str();std::size_t pos=0;std::uint64_t previous=0;
 while((pos=text.find("\"sequence\":",pos))!=std::string::npos){pos+=11;const auto seq=std::stoull(text.substr(pos));assert(seq>previous);previous=seq;}
 assert(std::memcmp(ram_before.data(),g_ram,kRamSize)==0);
 invalidate_loop_capture_owners();assert(loop_capture_stats().retained==135);assert(loop_capture_events()[134].reason==3);
 loop_capture_observe(c,0x3aa980);assert(loop_capture_stats().retained==135);
 start(c);w(0x1104,0xffffff00);c.r[19].w[0]=0x1100;loop_capture_observe(c,0x3a1608);assert(loop_capture_events().back().reason==1);
 configure_loop_capture(retail_sha256,true);for(unsigned i=0;i<5;++i)start(c,0x1000+i*0x1000);assert(loop_capture_stats().observed==1&&loop_capture_events()[0].reason==4);
 for(int i=0;i<200;++i)invalidate_loop_capture_owners();
 assert(loop_capture_stats().retained==128&&loop_capture_stats().dropped==73);
 disable_loop_capture();assert(loop_capture_stats().retained==128&&!loop_capture_enabled);
 std::ostringstream out;write_loop_capture_json(out);assert(out.str().find("evicted_samples")!=std::string::npos);std::cout<<out.str();
 configure_loop_capture(retail_sha256,true);c.r[4].w[0]=0;c.r[5].w[0]=1;loop_capture_observe(c,0x3aa378);loop_capture_observe(c,0x3a7968);assert(loop_capture_stats().observed==0);
 configure_loop_capture(retail_sha256,false);assert(!loop_capture_enabled);
}
