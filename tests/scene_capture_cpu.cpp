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
inline void set32(Reg128&r,std::uint32_t v){r.sd[0]=static_cast<std::int32_t>(v);}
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
 // Execute the actual packed sprite producer arm on both SPR banks, mirror
 // branches and depth override. Capture must preserve all guest CPU/RAM/SPR.
 for(unsigned bank=0;bank<2;++bank)for(unsigned mirror=0;mirror<4;++mirror)for(unsigned depth=0;depth<2;++depth){
  std::memcpy(g_ram,initial.data(),kRamSize);std::memset(g_spr,0x65,kScratchpadSize);
  constexpr unsigned sp=0x1e00000,component=0x1800000,command=0x1700000;
  Cpu original{};original.budget=1000;original.r[29].w[0]=sp;original.r[30].w[0]=0xd01850;
  original.r[20].w[0]=actor+64;original.r[19].w[0]=component;original.r[13].w[0]=0x70000000+bank*8192+256;
  original.r[16].w[0]=command;original.r[18].w[0]=0;original.r[22].w[0]=32;original.r[23].w[0]=48;
  store(g_ram+sp+296,0x127ab0u);store(g_ram+sp+352,0x1b5294u);
  store(g_ram+sp+208,3u);store(g_ram+sp+192,depth?0x87654321u:0u);
  store(g_ram+actor+64+144,std::uint64_t(mirror)<<33);store(g_ram+component,std::uint16_t(9));store(g_ram+component+2,std::uint16_t(17));store(g_ram+component+20,0u);
  for(unsigned i=0;i<32;++i){g_ram[sp+64+i]=0x20+i;g_ram[sp+128+i]=0x40+i;}
  std::vector<unsigned char>before(g_ram,g_ram+kRamSize);Cpu observed=original;
  capture::configure(true,frame_number);Cpu outer{};outer.r[29].w[0]=stack;outer.r[31].w[0]=0xdead0000;capture::begin(outer);
  original_sprite::run(original);std::memcpy(expected.data(),g_ram,kRamSize);std::vector<unsigned char>spr(g_spr,g_spr+kScratchpadSize);
  std::memcpy(g_ram,before.data(),kRamSize);std::memset(g_spr,0x65,kScratchpadSize);observed_sprite::run(observed);
  check(!std::memcmp(&original,&observed,sizeof(Cpu))&&!std::memcmp(expected.data(),g_ram,kRamSize)&&!std::memcmp(spr.data(),g_spr,kScratchpadSize));
  check(capture::pending.sprite_count==1&&capture::pending.sprite_rejected==0);
  const auto packet=capture::pending.sprites[0];check(packet.actor_slot==0&&packet.actor_address==actor&&packet.component_index==3&&packet.component_address==component);
  check(packet.scratch_offset==bank*8192+256&&!std::memcmp(packet.packet.data(),spr.data()+packet.scratch_offset,112));
  check(!std::memcmp(packet.local_vertices.data(),g_ram+sp+64,32)&&!std::memcmp(packet.projected_vertices.data(),g_ram+sp+128,32));
  check(!std::memcmp(packet.view_projection.data(),g_ram+0xd01850+80,128));
  check(!std::memcmp(packet.model_basis.data(),g_ram+0xd01850+336,48));
  check(!std::memcmp(packet.projected_origin.data(),g_ram+0xd01850+384,16));
  const auto bank_start=bank*8192;const auto dma_bytes=packet.scratch_offset-bank_start+112;
  ps2::at1_scene_provenance::observe_dma(0x80000000u+bank_start,std::span<const std::uint8_t>(g_spr+bank_start,dma_bytes),false);
  check(ps2::at1_scene_provenance::receipt_count==1&&ps2::at1_scene_provenance::receipts[0].identity.component_index==3);
  std::memset(g_spr,0,kScratchpadSize);check(capture::pending.sprites[0].packet==packet.packet);
  if(bank==1&&mirror==3&&depth==1){
   outer.r[29].w[0]-=16;store(g_ram+outer.r[29].w[0]+8,0xdead0000u);capture::end(outer);
   auto path=std::string(argv[2])+".sprites";auto *f=std::fopen(path.c_str(),"wb");check(capture::write_report(f));check(!std::fclose(f));
  }
 }
 // Use the real wrapper stack with primary actor slot zero, then run the
 // real PACKED writer in ordinary (non-snapshot) mode for two moved poses.
 namespace actor_motion=capture::actor_motion;
 constexpr unsigned sp=0x1e00000,component=0x1800000,command=0x1700000,offset=256;
 capture::configure(false,frame_number);
 std::uint64_t lifetime=0;
 float prior_x=0;
 for (unsigned i=0;i<2;++i) {
  source_frame=110+i;
  Cpu draw{};draw.budget=1000;draw.r[29].w[0]=sp+368;draw.r[31].w[0]=0x1b5294;
  field_sprite_stack(draw);check(draw.r[29].w[0]==sp && capture::field_sprite_caller(sp));
  draw.r[30].w[0]=actor_motion::context;draw.r[20].w[0]=actor+64;draw.r[19].w[0]=component;
  draw.r[13].w[0]=kScratchpadBase+offset;draw.r[16].w[0]=command;
  draw.r[18].w[0]=0;draw.r[22].w[0]=32;draw.r[23].w[0]=48;
  store(g_ram+actor_motion::context,command);store(g_ram+command,kScratchpadBase+offset);
  store(g_ram+sp+196,1u);store(g_ram+sp+208,0u);store(g_ram+sp+192,0u);
  store(g_ram+actor+64+8,0x1900000u);store(g_ram+actor+64+124,0u);store(g_ram+actor+64+144,std::uint64_t(0));
  store(g_ram+sp+128,0x7100u+i*64u);store(g_ram+sp+132,0x7200u);
  store(g_ram+sp+136,50u);store(g_ram+sp+140,0u);
  store(g_ram+sp+144,0x7200u+i*64u);store(g_ram+sp+148,0x7300u);
  store(g_ram+sp+152,50u);store(g_ram+sp+156,0u);
  store(g_ram+sp+296,0x1b5294u);actor_motion::reserve(draw,2);check(!actor_motion::pending.vertices);
  store(g_ram+sp+296,0x127ab0u);store(g_ram+sp+352,0x1db93cu);
  actor_motion::reserve(draw,2);check(!actor_motion::pending.vertices);
  store(g_ram+sp+352,0x1b5294u);
  store(g_ram+0xd11e24,actor);actor_motion::reserve(draw,2);check(!actor_motion::pending.vertices);
  store(g_ram+0xd11e24,actor+512);
  observed_sprite::run(draw);
  at1_geometry::Draw pose{};check(actor_motion::decode({g_spr+offset,112},pose));
  check(pose.motion_part==actor_motion::actor_namespace && pose.motion_lifetime);
  if(i) check(pose.motion_lifetime==lifetime && prior_x!=pose.vertices[0].x);
  lifetime=pose.motion_lifetime;prior_x=pose.vertices[0].x;
 }
 source_frame=100;
 // Unmatched caller, scratch bank crossing and changed owner must not attribute.
 std::memcpy(g_ram,initial.data(),kRamSize);capture::configure(true,frame_number);
 Cpu outer{};outer.r[29].w[0]=stack;outer.r[31].w[0]=0xdead0000;capture::begin(outer);
 Cpu bad{};bad.r[29].w[0]=0x1e00000;bad.r[30].w[0]=0xd01850;bad.r[20].w[0]=actor+64;bad.r[13].w[0]=0x70001ff0;
 store(g_ram+bad.r[29].w[0]+296,0x127ab0u);store(g_ram+bad.r[29].w[0]+352,0x1b5294u);
 capture::sprite_begin(bad);check(!capture::sprite_pending.active);
 bad.r[13].w[0]=0x70000100;store(g_ram+bad.r[29].w[0]+296,0x1234u);capture::sprite_begin(bad);check(!capture::sprite_pending.active);
 store(g_ram+bad.r[29].w[0]+296,0x127ab0u);capture::sprite_begin(bad);check(capture::sprite_pending.active);
 bad.r[19].w[0]^=4;capture::sprite_end(bad);check(!capture::sprite_pending.active&&capture::pending.sprite_count==0&&capture::pending.sprite_rejected==3);
 bad.r[19].w[0]^=4;bad.r[12].w[0]=bad.r[13].w[0];
 store(g_spr+256,std::uint64_t(0x60ab400000008001ull));store(g_spr+264,std::uint64_t(0xffffffffff535316ull));
 capture::pending.sprite_count=capture::kSpritePackets;capture::sprite_begin(bad);capture::sprite_end(bad);
 check(capture::pending.sprite_overflow&&capture::pending.sprite_count==capture::kSpritePackets);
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
 std::cout<<"source-pinned real wrapper, 4 yield cases CPU/RAM identical; immutable 30-slot snapshot; reject/fallback PASS\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
