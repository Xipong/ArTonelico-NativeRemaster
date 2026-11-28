// Optional private-disc differential. No compressed/decoded media is exported.
#include "at1_native_music.hpp"
#include "ps2/memory.hpp"
#include "ps2/mmi.hpp"
#include <array>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on=false;std::uint32_t g_watch_base=0,g_watch_end=0;
bool preempt(Cpu&){throw std::runtime_error("unexpected preemption");}
void watch_hit(unsigned,unsigned,const char*){throw std::runtime_error("unexpected watch");}
std::uint8_t slow_ld8(unsigned){throw std::runtime_error("device byte");}
std::uint16_t slow_ld16(unsigned){throw std::runtime_error("device halfword");}
std::uint32_t slow_ld32(unsigned){throw std::runtime_error("device word");}
void slow_st16(unsigned,std::uint16_t){throw std::runtime_error("device store");}
void set32(Reg128&r,std::uint32_t v){r.sd[0]=static_cast<std::int32_t>(v);}
}
#include "native_adx_real_aot.inc"
int main(int argc,char**argv)try {
 using namespace ps2;
 auto require=[](bool ok,const char*what){if(!ok)throw std::runtime_error(what);};
 require(argc==2,"elf required");std::ifstream f(argv[1],std::ios::binary);std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(f)),{});
 auto word=[&](unsigned p){require(p<=elf.size()-4,"elf bounds");std::uint32_t v;std::memcpy(&v,elf.data()+p,4);return v;};
 for(unsigned i=0;i<(elf[44]|unsigned(elf[45])<<8);++i){auto p=word(28)+i*32;if(word(p)!=1)continue;require(word(p+8)+word(p+16)<=kRamSize,"segment bounds");std::memcpy(g_ram+word(p+8),elf.data()+word(p+4),word(p+16));}
 constexpr unsigned input=0x1800000,left=0x1810000,right=0x1820000,stack=0x1830000,seed=0x1840000;
 std::vector<std::uint8_t> before(kRamSize),expected(kRamSize);
 unsigned tracks=0,blocks=0,nonzero=0,changed=0,member,count;int h0,h1,h2,h3,coef0,coef1;std::string hex;
 while(std::cin>>member>>count>>h0>>h1>>h2>>h3>>coef0>>coef1>>hex){
  (void)member;require(count>0&&count<=256&&hex.size()==count*72,"record bounds");
  auto digit=[](char c){return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:-1;};
  for(unsigned i=0;i<count*36;++i){const auto a=digit(hex[i*2]),b=digit(hex[i*2+1]);require(a>=0&&b>=0,"bad hex");g_ram[input+i]=a*16+b;}
  std::memset(g_ram+left,0xcd,count*64);std::memset(g_ram+right,0xdc,count*64);
  std::memset(g_ram+stack,0,116);g_ram[seed]=g_ram[seed+1]=0;std::memcpy(g_ram+stack+112,&seed,4);
  Cpu initial{};initial.r[15].d[0]=input;initial.r[25].d[0]=left;initial.r[8].d[0]=right;initial.r[29].d[0]=stack;
  initial.r[13].sd[0]=h0;initial.r[10].sd[0]=h1;initial.r[14].sd[0]=h2;initial.r[16].sd[0]=h3;
  initial.r[19].sd[0]=coef0;initial.r[18].sd[0]=coef1;initial.budget=100000000;initial.pc=0x3c0418;
  std::memcpy(before.data(),g_ram,kRamSize);auto original=initial;std::vector<Cpu> states;states.reserve(count);
  for(unsigned b=0;b<count;++b){original_block::run(original);states.push_back(original);original.r[15].sd[0]+=18;}
  std::memcpy(expected.data(),g_ram,kRamSize);std::memcpy(g_ram,before.data(),kRamSize);auto native=initial;
  for(unsigned b=0;b<count;++b){require(at1_native_music::decode_adx_stereo_block(native),"real block declined");require(!std::memcmp(&native,&states[b],sizeof(Cpu)),"CPU/history/cycle mismatch");native.r[15].sd[0]+=18;}
  require(!std::memcmp(g_ram,expected.data(),kRamSize),"full RAM/PCM mismatch");
  if(h0||h1||h2||h3){++nonzero;std::memcpy(g_ram,before.data(),kRamSize);auto zero=initial;for(unsigned r:{10u,13u,14u,16u})zero.r[r].sd[0]=0;require(at1_native_music::decode_adx_stereo_block(zero),"zero control declined");if(std::memcmp(g_ram+left,expected.data()+left,64)||std::memcmp(g_ram+right,expected.data()+right,64))++changed;}
  ++tracks;blocks+=count;
 }
 require(std::cin.eof(),"invalid record");require(tracks>0,"no tracks");
 std::cout<<"{\"tracks\":"<<tracks<<",\"blocks\":"<<blocks<<",\"nonzero_history_tracks\":"<<nonzero<<",\"zero_seed_changed_first_block\":"<<changed<<",\"full_cpu_matches\":"<<blocks<<",\"full_ram_tracks\":"<<tracks<<"}\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}
