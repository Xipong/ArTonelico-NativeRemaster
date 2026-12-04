#include "at1_native_music.hpp"
#include "ps2/memory.hpp"
#include "ps2/mmi.hpp"
#include <algorithm>
#include <cstring>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>
#include <vector>
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};

unsigned polls=0,native_pairs=0;
bool preempt(Cpu&){++polls;return true;}
std::uint8_t slow_ld8(unsigned){throw std::runtime_error("unexpected device byte");}
std::uint32_t slow_ld32(unsigned){throw std::runtime_error("unexpected device word");}
void slow_st16(unsigned,std::uint16_t){throw std::runtime_error("unexpected device store");}
void set32(Reg128&r,std::uint32_t v){r.sd[0]=static_cast<std::int32_t>(v);}
void pair(Cpu&c){at1_native_music::decode_adx_stereo_pair(c);++native_pairs;}
}
#include "native_adx_stereo_aot.inc"
int main(int argc,char**argv) try {
 using namespace ps2;unsigned cases=0,checks=0;
 auto check=[&](bool ok){++checks;if(!ok)throw std::runtime_error("stereo ADX check "+std::to_string(checks)+" case "+std::to_string(cases));};
 check(argc==2);std::ifstream f(argv[1],std::ios::binary);std::vector<std::uint8_t>elf((std::istreambuf_iterator<char>(f)),{});
 auto word=[&](unsigned p){std::uint32_t v;std::memcpy(&v,elf.data()+p,4);return v;};
 for(unsigned i=0;i<(elf[44]|unsigned(elf[45])<<8);++i){auto p=word(28)+i*32;if(word(p)!=1)continue;check(word(p+8)+word(p+16)<=kRamSize);std::memcpy(g_ram+word(p+8),elf.data()+word(p+4),word(p+16));}
 std::mt19937 random(9903);std::vector<std::uint8_t>before(kRamSize),expected(kRamSize);
 const unsigned input=0x1800000,left=0x1801000,right=0x1802000;
 auto state=[&](){Cpu c;auto*p=reinterpret_cast<std::uint8_t*>(&c);for(unsigned i=0;i<sizeof c;++i)p[i]=random();c.r[0]={};c.r[15].d[0]=input;c.r[25].d[0]=left;c.r[8].d[0]=right;c.r[21].d[0]=65535;c.r[22].d[0]=32768;c.r[24].d[0]=32767;for(unsigned r:{20,23})c.r[r].d[0]=1+random()%32768;for(unsigned r:{10,13,14,16,18,19})c.r[r].sd[0]=std::int16_t(random());c.budget=int(random()%200)-100;c.pc=0x3c04e8;return c;};
 auto run=[&](Cpu original,bool loop){
  ++cases;for(unsigned i=0;i<64;++i){g_ram[left+i]=std::uint8_t(random());g_ram[right+i]=std::uint8_t(random());}
  auto native=original;std::memcpy(before.data(),g_ram,kRamSize);auto count=polls;
  if(loop)original_loop::run(original);else original_pair::run(original);
  auto expected_polls=polls-count;std::memcpy(expected.data(),g_ram,kRamSize);std::memcpy(g_ram,before.data(),kRamSize);count=polls;
  if(loop)native_loop::run(native);else pair(native);
  check(polls-count==expected_polls);
  if(std::memcmp(&original,&native,sizeof(Cpu))){for(unsigned r=0;r<32;++r)if(std::memcmp(&original.r[r],&native.r[r],16))std::cerr<<"r"<<r<<" "<<original.r[r].sd[0]<<" "<<native.r[r].sd[0]<<'\n';std::cerr<<"budget "<<original.budget<<" "<<native.budget<<'\n';}
  check(!std::memcmp(&original,&native,sizeof(Cpu)));check(!std::memcmp(expected.data(),g_ram,kRamSize));
 };
 // Exercise both channel byte values, independent scales and histories,
 // clipping, predictor overflow and aliased PCM destinations.
 for(unsigned byte=0;byte<256;++byte)for(unsigned mode=0;mode<8;++mode){auto c=state();g_ram[input]=byte;g_ram[input+18]=(mode&1)?byte:255-byte;
  if(mode==0)c.r[23].d[0]=1;
  if(mode==1){c.r[20].d[0]=c.r[23].d[0]=32768;for(unsigned r:{10,13,14,16,18,19})c.r[r].sd[0]=-32768;}
  if(mode==2){c.r[18].sd[0]=-3667;c.r[19].sd[0]=7334;}
  if(mode==3)c.r[8].d[0]=left;
  if(mode==4)c.r[8].d[0]=left+2;
  if(mode==5)c.r[25].d[0]=right+2;
  if(mode==6)c.r[25].d[0]=input+18;
  if(mode==7){c.r[8].d[0]=input;c.r[25].d[0]=input+18;}
  run(c,false);
 }
 for(unsigned i=0;i<512;++i){auto c=state();g_ram[input]=random();g_ram[input+18]=random();run(c,false);}
 for(int budget:{-100,-1,0,1,80,83,86,92,10000})for(unsigned pairs:{1u,2u,16u}){auto c=state();c.budget=budget;c.r[30].sd[0]=int(pairs*2)-2;for(unsigned i=0;i<34;++i)g_ram[input+i]=random();run(c,true);}
 // Compare editable table entries and PCM that overlaps the lookup table.
 for (unsigned i=0;i<16;++i) {
  auto c=state();
  std::uint32_t delta=random();
  std::memcpy(g_ram+0xa736c8+4*i,&delta,4);
  g_ram[input]=g_ram[input+18]=i;
  c.r[25].w[0]=0xa736c8+4*i;
  run(c,false);
 }
 std::cout<<"{\"cases\":"<<cases<<",\"checks\":"<<checks<<",\"native_pairs\":"<<native_pairs<<",\"preemptions\":"<<polls<<"}\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}
