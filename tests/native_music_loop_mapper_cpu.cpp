#include "at1_audio_loop_contract.hpp"
#include "ps2/memory.hpp"
#include <cassert>
#include <algorithm>
#include <iostream>
namespace ps2 {bool g_watch_on=false;alignas(16) std::uint8_t g_ram[kRamSize]{};std::uint8_t g_spr[kScratchpadSize]{};}
using namespace ps2::at1_native_music;
LoopCapture header(){LoopCapture e{};e.generation=1;e.member=17;e.h=0x1000;e.t=0x2000;e.d=0x3000;e.j=0x4000;
 e.pc=0x3a1608;e.header_bytes=64;e.header_version=3;e.header_hash=42;
 auto &d=e.d_values;d[0]=256;d[2]=64;d[3]=136;d[4]=192;d[5]=280;d[10]=123;d[14]=1;d[16]=48000;d[17]=32;d[18]=2;d[19]=18;d[20]=0x12020403;
 e.h_values={2,1,7,0,0,0,0};return e;}
LoopMapping block(LoopMapper &m,LoopCapture &e,unsigned frames=32){auto&t=e.t_values;auto&d=e.d_values;
 e.pc=0x399688;e.j_values={3,2,frames/16,frames/16,0,0};d[9]=t[3]-t[4];const auto visible=std::min(frames,d[9]);
 auto mapped=m.consume(e);assert(mapped.candidate&&mapped.frames==visible&&mapped.source_frame==t[2]);
 e.pc=0x3a1d44;t[0]+=visible;t[1]+=frames/32*36;t[2]+=visible;t[4]+=visible;t[5]+=frames/32*36;d[10]+=visible;m.consume(e);
 assert(m.phase!=LoopMapPhase::Rejected);return mapped;}
void intro(LoopMapper&m,LoopCapture&e){m.consume(e);e.t_values={0,64,0,64,0,64,0x3aa980,e.h};block(m,e);block(m,e);
 e.pc=0x3aa980;e.current_history_hash=901;m.consume(e);assert(m.phase==LoopMapPhase::IntroTransition);
 e.pc=0x3aaa08;e.t_values[3]=e.d_values[4]-e.d_values[2];e.t_values[4]=0;e.t_values[5]=136;e.saved_history_hash=901;m.consume(e);assert(m.phase==LoopMapPhase::Body);
 e.t_values[6]=0x3aaa38;}
void wrap(LoopMapper&m,LoopCapture&e){while(e.t_values[4]<e.t_values[3])block(m,e);
 e.pc=0x3aaa38;e.current_history_hash=555;m.consume(e);assert(m.phase==LoopMapPhase::RepeatTransition);
 e.pc=0x3aaba0;e.current_history_hash=901;e.t_values[2]=64;e.t_values[4]=0;e.t_values[5]=136;m.consume(e);assert(m.phase==LoopMapPhase::Restored);
 e.pc=0x3aabb0;++e.h_values[2];m.consume(e);assert(m.phase==LoopMapPhase::Body);}
int main(){
 // An intro seek must fail before any replacement PCM can be admitted.
 for(unsigned changed : {0u, 65u, 100u, 0xffffffffu}) {
   LoopMapper guard;auto bad=header();guard.consume(bad);
   bad.pc=0x399688;bad.t_values={0,64,0,64,0,changed,0x3aa980,bad.h};
   bad.j_values={3,2,2,2,0,0};bad.d_values[9]=256;
   assert(!guard.consume(bad).candidate && guard.phase==LoopMapPhase::Rejected);
 }
 // The same guard holds after a correctly published intro block.
 {
   LoopMapper guard;auto bad=header();guard.consume(bad);
   bad.t_values={0,64,0,64,0,64,0x3aa980,bad.h};block(guard,bad);
   ++bad.t_values[5];bad.pc=0x399688;
   assert(!guard.consume(bad).candidate && guard.phase==LoopMapPhase::Rejected);
 }
 LoopMapper m;auto e=header();intro(m,e);for(int i=0;i<64;++i)wrap(m,e);assert(m.wraps==64&&m.publication_pairs==258);
 auto clean=m;auto base=e;
 for(int kind=0;kind<12;++kind){m=clean;e=base;e.pc=0x399688;e.j_values={3,2,2,2,0,0};
  switch(kind){case 0:++e.generation;break;case 1:++e.member;break;case 2:++e.t_values[2];break;case 3:++e.d_values[10];break;case 4:e.d_values[11]=1;break;case 5:e.pc=0x3aabb0;break;case 6:e.reason=3;break;case 7:e.t_values[6]=0;break;case 8:e.j_values[2]=1;break;case 9:e.j_values[2]=512;e.j_values[3]=512;break;case 10:++e.d_values[3];break;case 11:e.j+=4;break;}
  assert(!m.consume(e).candidate&&m.phase==LoopMapPhase::Rejected);e=base;assert(!m.consume(e).candidate); // sticky
 }
 m=clean;e=base;e.pc=0x399688;e.j_values={3,2,2,2,0,0};assert(m.consume(e).candidate);assert(!m.consume(e).candidate&&m.phase==LoopMapPhase::Rejected); // missing publication
 m=clean;e=base;for(int i=0;i<4;++i)block(m,e);e.pc=0x3aaa38;e.h_values[1]=0;assert(!m.consume(e).candidate&&m.phase==LoopMapPhase::Rejected);
 m=LoopMapper{};e=header();e.d_values[2]=65;m.consume(e);assert(m.phase==LoopMapPhase::Rejected);
 // Partial end: 129 visible body frames, five complete compressed blocks.
 m=LoopMapper{};e=header();e.d_values[0]=259;e.d_values[4]=193;e.d_values[5]=316;
 intro(m,e);for(int i=0;i<3;++i)wrap(m,e);assert(m.wraps==3&&m.publication_pairs==17);
 m=LoopMapper{};e=header();e.d_values[4]=193; // stale floor byte endpoint
 m.consume(e);assert(m.phase==LoopMapPhase::Rejected);
 for(unsigned remaining:{0u,2u,32u}){
  m=LoopMapper{};e=header();e.d_values[4]=193;e.d_values[5]=316;intro(m,e);
  for(int i=0;i<4;++i){block(m,e);}
  e.pc=0x399688;e.j_values={3,2,2,2,0,0};e.d_values[9]=remaining;
  assert(!m.consume(e).candidate&&m.phase==LoopMapPhase::Rejected);
 }
 std::cout<<"shadow mapper:64 wraps, sticky seek/reset/identity/cadence/off rejection PASS\n";
}
