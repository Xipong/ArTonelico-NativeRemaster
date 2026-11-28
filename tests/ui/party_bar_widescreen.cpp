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
namespace ps2 { void slow_ld128(std::uint32_t,Reg128&){throw std::runtime_error("IO128");} void slow_st128(std::uint32_t,const Reg128&){throw std::runtime_error("IO128");} }
void initialize(Cpu&,unsigned);void style(Cpu&,unsigned);void update(Cpu&,unsigned);void draw(Cpu&,unsigned);void bar(Cpu&,unsigned);void solid(Cpu&,unsigned);void color(Cpu&,unsigned);void descriptor(Cpu&,unsigned);
unsigned solid_calls=0;unsigned descriptor_sp=0;unsigned active_descriptor=0;
void observe_solid(const Cpu&c){
 const auto sp=c.r[29].w[0];check(sp+256==descriptor_sp,"bar descriptor stack delta");
 check(ld32(sp+32)==0x1246d8||ld32(sp+32)==0x12487c,"solid caller");
 check(ld32(sp+200)==0x124458&&ld32(sp+240)==0x118f84,"bar wrapper chain");
 check(ld32(sp+168)==active_descriptor,"saved descriptor ownership");++solid_calls;
}
void unit_0001(Cpu&,unsigned,unsigned){throw std::runtime_error("unexpected flush");}
void unit_0003(Cpu&c,unsigned e,unsigned d){check(e==267,"solid endpoint");solid(c,d);}
void unit_0004(Cpu&c,unsigned e,unsigned){check(e==256,"alpha endpoint");c.r[2].w[0]=128;c.pc=c.r[31].w[0];}
void unit_0008(Cpu&c,unsigned e,unsigned d){check(e==287,"init endpoint");initialize(c,d);}
void unit_0009(Cpu&c,unsigned e,unsigned d){switch(e){case 3:style(c,d);break;case 11:update(c,d);break;case 12:draw(c,d);break;case 15:bar(c,d);break;default:throw std::runtime_error("unexpected bar number/entry");}}
void unit_000D(Cpu&c,unsigned e,unsigned d){check(e==151,"color endpoint");color(c,d);}
void unit_000F(Cpu&,unsigned,unsigned){throw std::runtime_error("unexpected rotated mode-0 bar");}
// PRODUCERS
int main(int argc,char**argv){try{
 check(argc==2,"ELF");std::ifstream f(argv[1],std::ios::binary);std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(f)),{});check(elf.size()==9974324,"retail size");std::copy(elf.begin()+0x1000,elf.end(),g_ram+0x100000);
 constexpr unsigned ctx=0x1c00000,buffer=0x1c01000,card=0x1b00000,sp=0x1d00000;
 active_descriptor=card+212+7*48;descriptor_sp=sp;
 auto &patch=at1_widescreen::session();std::string error;
 std::vector<std::vector<std::uint64_t>> originals;unsigned case_index=0;
 for(unsigned pass=0;pass<7;++pass){
 if(pass==1){check(patch.bind_cold_boot(elf,error),error.c_str());check(patch.begin_frame(1),"active frame");}
 case_index=0;
 for(unsigned current:{0u,1u,20u,40u,79u,80u,100u}){
  std::memcpy(g_ram+card+212,g_ram+0x418230,14*48);st32(active_descriptor+32,current);st8(card+13,1);st16(card+112,1);st16(card+104,pass==2?5:0);
  st32(sp+2232,card);st32(sp+2216,0x1163f4);st32(sp+2256,pass==3?0:0x2c09b8);st32(sp+2464,0x2c18f4);st32(sp+2520,0x2c22d4);st32(sp+2544,pass==4?0:0x327d34);
  if(pass==5)patch.finish_frame(1);if(pass==6){patch.begin_frame(2);patch.movie_packet();}st32(active_descriptor+36,80);st32(active_descriptor+40,0);st32(active_descriptor+44,80);
  st32(ctx,buffer);st32(ctx+48,1);std::memset(g_ram+buffer,0,16384);solid_calls=0;
  Cpu c{};c.budget=1000000;c.r[29].w[0]=sp;c.r[21].w[0]=active_descriptor;c.r[23].w[0]=ctx;c.r[22].w[0]=(1728+20)*16;c.r[30].w[0]=(1824+30)*16;
  descriptor(c,0);check(c.pc==0x118f84&&c.r[29].w[0]==sp,"type42 completion ABI");
  check(solid_calls>0&&solid_calls<=16,"bounded bar producers");check(ld8(sp+1984+145)==0,"party bar numeric overlay disabled by original source");
  const auto bytes=ld32(ctx)-buffer;check(bytes==solid_calls*48,"exact complete bar packet count");
  std::vector<std::uint64_t> packet(bytes/8);std::memcpy(packet.data(),g_ram+buffer,bytes);
  if(pass==0)originals.push_back(packet);
  else{
   const auto &old=originals.at(case_index);check(packet.size()==old.size(),"unchanged size");
   for(unsigned i=0;i<packet.size();++i){auto want=old[i];if(pass==1&&(i%6==4||i%6==5))want=(want&~65535ull)|((3*(want&65535)+32768)/4);check(packet[i]==want,"exact XYZ-only complete scoped transform");}
  }
  ++case_index;
  if(pass!=0)continue;
  for(unsigned at=0;at<bytes;at+=48){
   const auto first=ld64(buffer+at+32),second=ld64(buffer+at+40);
   const int x1=int(first&65535)/16-1728,y1=int((first>>16)&65535)/16-1824;
   const int x2=int(second&65535)/16-1728,y2=int((second>>16)&65535)/16-1824;
   check(x1>=55&&x2<=135&&(current>80||x1<=x2)&&y1>=89&&y2<=93&&y1<=y2,"bar inside original descriptor extent");
  }
 }
 }
 std::cout<<"PASS: complete scoped XYZ transform and mode/caller/frame/movie refusals; original type42 init/style/update/full bar packets, seven HP fractions, exact saved descriptor and caller chain; no numeric overlay in original mode0\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
