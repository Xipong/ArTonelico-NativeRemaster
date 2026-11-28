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
bool g_watch_on=false; std::uint32_t g_watch_base=0,g_watch_end=0;
unsigned polls=0,native_pairs=0;
bool preempt(Cpu&){++polls;return true;}
void watch_hit(unsigned,unsigned,const char*){throw std::runtime_error("unexpected watch");}
std::uint8_t slow_ld8(unsigned){throw std::runtime_error("unexpected device byte");}
std::uint32_t slow_ld32(unsigned){throw std::runtime_error("unexpected device word");}
void slow_st16(unsigned,std::uint16_t){throw std::runtime_error("unexpected device store");}
void set32(Reg128&r,std::uint32_t v){r.sd[0]=static_cast<std::int32_t>(v);}
bool pair(Cpu&c){const bool ok=at1_native_music::decode_adx_pair(c);native_pairs+=ok;return ok;}
}
#include "native_adx_pair_aot.inc"
int main(int argc,char**argv) try {
 using namespace ps2;unsigned cases=0,checks=0;
 auto check=[&](bool ok){++checks;if(!ok)throw std::runtime_error("ADX pair check "+std::to_string(checks)+" case "+std::to_string(cases));};
 check(argc==2);std::ifstream f(argv[1],std::ios::binary);std::vector<std::uint8_t>elf((std::istreambuf_iterator<char>(f)),{});
 auto word=[&](unsigned p){std::uint32_t v;std::memcpy(&v,elf.data()+p,4);return v;};
 for(unsigned i=0;i<(elf[44]|unsigned(elf[45])<<8);++i){auto p=word(28)+i*32;if(word(p)!=1)continue;check(word(p+8)+word(p+16)<=kRamSize);std::memcpy(g_ram+word(p+8),elf.data()+word(p+4),word(p+16));}
 std::mt19937 random(903);std::vector<std::uint8_t>before(kRamSize),expected(kRamSize);
 const unsigned input=0x1800000,output=0x1801000;
 auto state=[&](){Cpu c;auto*p=reinterpret_cast<std::uint8_t*>(&c);for(unsigned i=0;i<sizeof c;++i)p[i]=random();c.r[0]={};c.r[13].d[0]=input;c.r[6].d[0]=output;c.r[11].d[0]=0xa736c8;c.r[8].d[0]=65535;c.r[9].d[0]=32768;c.r[25].d[0]=32767;c.r[15].d[0]=1+random()%32768;for(unsigned r:{5,14,16,17})c.r[r].sd[0]=std::int16_t(random());c.budget=int(random()%200)-100;c.pc=0x3bfeb8;return c;};
 auto run=[&](Cpu original,bool loop){
  ++cases;for(unsigned i=0;i<64;++i)g_ram[output+i]=std::uint8_t(random());
  auto native=original;std::memcpy(before.data(),g_ram,kRamSize);auto count=polls;
  if(loop)original_loop::run(original);else original_pair::run(original);
  auto expected_polls=polls-count;std::memcpy(expected.data(),g_ram,kRamSize);std::memcpy(g_ram,before.data(),kRamSize);count=polls;
  if(loop)native_loop::run(native);else check(pair(native));
  check(polls-count==expected_polls);
  if(std::memcmp(&original,&native,sizeof(Cpu))){for(unsigned r=0;r<32;++r)if(std::memcmp(&original.r[r],&native.r[r],16))std::cerr<<"r"<<r<<" "<<original.r[r].sd[0]<<" "<<native.r[r].sd[0]<<'\n';std::cerr<<"budget "<<original.budget<<" "<<native.budget<<'\n';}
  check(!std::memcmp(&original,&native,sizeof(Cpu)));check(!std::memcmp(expected.data(),g_ram,kRamSize));
 };
 // Every nibble combination, clipping/predictor extremes, arbitrary high 64-bit
 // register halves, both multiplier pipelines and all untouched guest RAM.
 for(unsigned byte=0;byte<256;++byte)for(unsigned mode=0;mode<5;++mode){auto c=state();g_ram[input]=byte;if(mode==0)c.r[15].d[0]=1;if(mode==1){c.r[15].d[0]=32768;for(unsigned r:{5,14,16,17})c.r[r].sd[0]=-32768;}if(mode==2){c.r[16].sd[0]=-3667;c.r[17].sd[0]=7334;}run(c,false);}
 for(int budget:{-100,-1,0,1,38,43,44,49,1000})for(unsigned pairs:{1u,2u,16u}){auto c=state();c.budget=budget;c.r[7].sd[0]=int(pairs*2)-2;for(unsigned i=0;i<16;++i)g_ram[input+i]=random();run(c,true);}
 // Transactional fallbacks, including self-modifying code/table, watchpoints,
 // noncanonical/misaligned/code destinations and coefficient/scale contracts.
 auto refuse=[&](Cpu c){auto saved=c;std::memcpy(before.data(),g_ram,kRamSize);check(!pair(c));check(!std::memcmp(&saved,&c,sizeof c));check(!std::memcmp(before.data(),g_ram,kRamSize));};
 auto c=state();g_watch_on=true;refuse(c);g_watch_on=false;
 for(unsigned r:{5u,14u,16u,17u}){auto d=c;d.r[r].sd[0]=32768;refuse(d);}
 for(auto dest:{std::uint64_t(output+1),std::uint64_t(0x3bfeb8),std::uint64_t(0xa736c8),std::uint64_t(kRamSize-2),std::uint64_t(0x70000000),std::uint64_t(output+(1ull<<32))}){auto d=c;d.r[6].d[0]=dest;refuse(d);}
 for(unsigned r:{8u,9u,11u,25u}){auto d=c;++d.r[r].d[0];refuse(d);}
 for(auto scale:{0u,32769u}){auto d=c;d.r[15].d[0]=scale;refuse(d);}
 {auto d=c;d.budget=INT32_MIN;refuse(d);d=c;d.r[13].d[0]=kRamSize;refuse(d);}
 g_ram[0x3bfeb8]^=1;refuse(c);g_ram[0x3bfeb8]^=1;g_ram[0xa736c8]^=1;refuse(c);g_ram[0xa736c8]^=1;
 std::cout<<"{\"cases\":"<<cases<<",\"checks\":"<<checks<<",\"native_pairs\":"<<native_pairs<<",\"preemptions\":"<<polls<<"}\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}
