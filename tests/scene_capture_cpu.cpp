#include "at1_scene_capture.hpp"
#include "ps2/mmi.hpp"
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>
namespace ps2 {
std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on=false;std::uint32_t g_watch_base=0,g_watch_end=0;
void watch_hit(unsigned,unsigned,const char*){throw std::runtime_error("unexpected watch");}
std::uint8_t slow_ld8(unsigned){throw std::runtime_error("unexpected slow read");}
void slow_ld128(unsigned,Reg128&){throw std::runtime_error("unexpected slow read");}
void slow_st32(unsigned,std::uint32_t){throw std::runtime_error("unexpected slow write");}
std::uint16_t slow_ld16(unsigned){throw std::runtime_error("unexpected slow read");}
std::uint32_t slow_ld32(unsigned){throw std::runtime_error("unexpected slow read");}
std::uint64_t slow_ld64(unsigned){throw std::runtime_error("unexpected slow read");}
void slow_st8(unsigned,std::uint8_t){throw std::runtime_error("unexpected slow write");}
void slow_st64(unsigned,std::uint64_t){throw std::runtime_error("unexpected slow write");}
void slow_st128(unsigned,const Reg128&){throw std::runtime_error("unexpected slow write");}
unsigned calls=0,pause_at=0;std::uint64_t source_frame=100;
std::uint64_t frame_number(){return source_frame;}
void callee(Cpu &c,unsigned address){
    // Controlled downstream draw: tests the real outer wrapper and read-only
    // hooks, NOT the full actor renderer or a reconstructed in-game camera.
    const unsigned addresses[]{0x1af380,0x1afcf0,0x1b0fc0};
    if(address!=addresses[calls%3])throw std::runtime_error("wrong call order");
    store(g_ram+0xd01850+208+calls*4,0x12340000u+calls);
    ++calls;c.pc=c.r[31].w[0];if(calls==pause_at)c.pc=0xbeef0000;
}
}
#include "scene_capture_aot.inc"
int main(int argc,char **argv){try{
 using namespace ps2;namespace capture=ps2::at1_scene_capture;
 auto check=[](bool ok){if(!ok)throw std::runtime_error("scene capture check failed");};
 check(argc==3);std::ifstream file(argv[1],std::ios::binary);std::vector<unsigned char>elf((std::istreambuf_iterator<char>(file)),{});
 auto word=[&](unsigned p){unsigned v;std::memcpy(&v,elf.data()+p,4);return v;};
 for(unsigned i=0;i<(elf[44]|unsigned(elf[45])<<8);++i){auto p=word(28)+i*32;if(word(p)!=1)continue;check(word(p+8)+word(p+16)<=kRamSize);std::memcpy(g_ram+word(p+8),elf.data()+word(p+4),word(p+16));}
 check(capture::source_matches());
 constexpr unsigned actor=0x1a00000,stack=0x1f00000;
 for(unsigned i=0;i<30;++i){store(g_ram+0xd11e20+i*4,actor+i*512);for(unsigned j=0;j<432;++j)g_ram[actor+i*512+j]=(i+j)&255;}
 for(unsigned i=0;i<16;++i)g_ram[capture::kOriginAddress+i]=0x40+i;
 std::vector<unsigned char>initial(g_ram,g_ram+kRamSize),expected(kRamSize);
 auto run=[&](auto fn,Cpu &c){unsigned turns=0;do{fn(c);if(c.pc==0xdead0000)return;c.pc=c.r[31].w[0];check(++turns<=3);}while(true);};
 for(unsigned pause=0;pause<=3;++pause){
  Cpu original{};original.pc=0x1b248c;original.budget=1000;original.r[29].w[0]=stack;original.r[31].w[0]=0xdead0000;original.r[4].w[0]=17;
  Cpu observed=original;pause_at=pause;calls=0;std::memcpy(g_ram,initial.data(),kRamSize);run(original_aot::run,original);std::memcpy(expected.data(),g_ram,kRamSize);
  std::memcpy(g_ram,initial.data(),kRamSize);calls=0;capture::configure(true,frame_number);run(observed_aot::run,observed);
  check(!std::memcmp(&original,&observed,sizeof(Cpu)));check(!std::memcmp(expected.data(),g_ram,kRamSize));
  capture::Frame snap;check(capture::latest(snap));check(snap.transaction==1&&snap.source_frame==100);check(snap.table_unchanged&&snap.actor_positions_restored);
  check(snap.actors[0].source_address==actor&&snap.actors[29].source_address==actor+29*512);
  check(snap.origin_unchanged);check(!std::memcmp(snap.origin_before.data(),initial.data()+capture::kOriginAddress,16));
  auto copy=snap;g_ram[actor+96]^=255;g_ram[capture::kOriginAddress]^=255;check(capture::latest(snap));check(!std::memcmp(&copy,&snap,sizeof snap));
 }
 // Two successive source observations still execute exactly one original draw
 // each. Source frame is provenance, not an actor allocation generation.
 capture::configure(true,frame_number);
 for(unsigned frame=100;frame<102;++frame){
  source_frame=frame;Cpu original{};original.pc=0x1b248c;original.budget=1000;original.r[29].w[0]=stack;original.r[31].w[0]=0xdead0000;
  Cpu observed=original;pause_at=0;calls=0;std::memcpy(g_ram,initial.data(),kRamSize);g_ram[capture::kOriginAddress]=frame;
  run(original_aot::run,original);std::memcpy(expected.data(),g_ram,kRamSize);
  calls=0;std::memcpy(g_ram,initial.data(),kRamSize);g_ram[capture::kOriginAddress]=frame;run(observed_aot::run,observed);
  check(calls==3&&!std::memcmp(&original,&observed,sizeof(Cpu))&&!std::memcmp(expected.data(),g_ram,kRamSize));
  capture::Frame f;check(capture::latest(f));check(f.source_frame==frame&&f.transaction==frame-99&&f.origin_before[0]==frame&&f.origin_unchanged);
 }
 source_frame=100;
 // Disabled path changes no observation or game bytes.
 capture::configure(false);Cpu c{};c.r[29].w[0]=stack;c.r[31].w[0]=0xdead0000;capture::begin(c);check(capture::stats.begun==0);
 // Refuse watched RAM, unsupported pointers, duplicate identities and code drift.
 for(unsigned fault=0;fault<4;++fault){std::memcpy(g_ram,initial.data(),kRamSize);capture::configure(true,frame_number);
  if(fault==0)g_watch_on=true;if(fault==1)store(g_ram+0xd11e20,0x70000000u);if(fault==2)store(g_ram+0xd11e24,actor);if(fault==3)g_ram[0x1b248c]^=1;
  auto cpu=c;std::memcpy(expected.data(),g_ram,kRamSize);capture::begin(c);check(capture::stats.rejected==1);check(!std::memcmp(&c,&cpu,sizeof c));check(!std::memcmp(expected.data(),g_ram,kRamSize));g_watch_on=false;
 }
 std::memcpy(g_ram,initial.data(),kRamSize);capture::configure(true,frame_number);capture::begin(c);capture::begin(c);check(capture::stats.interrupted==1);
 c.r[29].w[0]-=16;store(g_ram+c.r[29].w[0]+8,0xdead0000u);++source_frame;capture::end(c);check(capture::stats.rejected==1);--source_frame;
 capture::configure(true,frame_number);c.r[29].w[0]=stack;capture::begin(c);c.r[29].w[0]-=16;store(g_ram+c.r[29].w[0]+8,0xdead0000u);capture::end(c);
 // An origin change inside a transaction is visible, never silently accepted
 // as a stable transform input. Observing it changes neither CPU nor RAM.
 capture::Frame stable;check(capture::latest(stable));
 c.r[29].w[0]=stack;capture::begin(c);g_ram[capture::kOriginAddress]^=0x80;
 c.r[29].w[0]-=16;store(g_ram+c.r[29].w[0]+8,0xdead0000u);
 auto untouched=c;std::memcpy(expected.data(),g_ram,kRamSize);capture::end(c);
 check(!std::memcmp(&untouched,&c,sizeof c)&&!std::memcmp(expected.data(),g_ram,kRamSize));
 capture::Frame changed;check(capture::latest(changed));check(!changed.origin_unchanged&&changed.origin_before==stable.origin_before&&changed.origin_after[0]==(changed.origin_before[0]^0x80));
 auto *report=std::fopen(argv[2],"wb");check(capture::write_report(report));check(!std::fclose(report));
 std::cout<<"source-pinned real wrapper, 4 yield cases CPU/RAM identical; immutable 30-slot snapshot; native snapshot lifecycle PASS\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
