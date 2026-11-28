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
std::uint16_t slow_ld16(unsigned){throw std::runtime_error("unexpected device halfword");}
std::uint32_t slow_ld32(unsigned){throw std::runtime_error("unexpected device word");}
void slow_st16(unsigned,std::uint16_t){throw std::runtime_error("unexpected device store");}
void set32(Reg128&r,std::uint32_t v){r.sd[0]=static_cast<std::int32_t>(v);}
bool pair(Cpu&c){const bool ok=at1_native_music::decode_adx_stereo_block(c);native_pairs+=ok;return ok;}
}
#include "native_adx_stereo_block_aot.inc"
int main(int argc,char**argv) try {
 using namespace ps2;unsigned cases=0,checks=0;
 auto check=[&](bool ok){++checks;if(!ok)throw std::runtime_error("stereo block check "+std::to_string(checks)+" case "+std::to_string(cases));};
 check(argc==2);std::ifstream f(argv[1],std::ios::binary);std::vector<std::uint8_t>elf((std::istreambuf_iterator<char>(f)),{});
 auto word=[&](unsigned p){std::uint32_t v;std::memcpy(&v,elf.data()+p,4);return v;};
 for(unsigned i=0;i<(elf[44]|unsigned(elf[45])<<8);++i){auto p=word(28)+i*32;if(word(p)!=1)continue;check(word(p+8)+word(p+16)<=kRamSize);std::memcpy(g_ram+word(p+8),elf.data()+word(p+4),word(p+16));}
 std::mt19937 random(219903);std::vector<std::uint8_t>before(kRamSize),expected(kRamSize);
 const unsigned input=0x1800000,left=0x1801000,right=0x1802000,seed=0x1803000,stack=0x1804000;
 auto put=[&](unsigned p,std::int32_t v){std::memcpy(g_ram+p,&v,4);};
 auto state=[&](){Cpu c;auto*p=reinterpret_cast<std::uint8_t*>(&c);for(unsigned i=0;i<sizeof c;++i)p[i]=random();c.r[0]={};c.r[15].d[0]=input;c.r[25].d[0]=left;c.r[8].d[0]=right;c.r[29].d[0]=stack;for(unsigned r:{10,13,14,16,18,19})c.r[r].sd[0]=std::int16_t(random());c.budget=1636+random()%10000;c.pc=0x3c0418;
  for(unsigned i=0;i<36;++i){g_ram[input+i]=random();}g_ram[input]&=127;g_ram[input+18]&=127;for(unsigned i=0;i<2;++i){g_ram[seed+i]=random();}
  put(stack+12,std::int16_t(random()));put(stack+16,std::int16_t(random()));put(stack+20,random());put(stack+112,seed);return c;};
 auto run=[&](Cpu original){
  ++cases;for(unsigned i=0;i<64;++i){g_ram[left+i]=std::uint8_t(random());g_ram[right+i]=std::uint8_t(random());}
  auto native=original;std::memcpy(before.data(),g_ram,kRamSize);auto count=polls;
  original_block::run(original);
  auto expected_polls=polls-count;std::memcpy(expected.data(),g_ram,kRamSize);std::memcpy(g_ram,before.data(),kRamSize);count=polls;
  native_block::run(native);
  check(polls-count==expected_polls);
  if(std::memcmp(&original,&native,sizeof(Cpu))){for(unsigned r=0;r<32;++r)if(std::memcmp(&original.r[r],&native.r[r],16))std::cerr<<"r"<<r<<" "<<original.r[r].sd[0]<<" "<<native.r[r].sd[0]<<'\n';std::cerr<<"budget "<<original.budget<<" "<<native.budget<<'\n';}
  check(!std::memcmp(&original,&native,sizeof(Cpu)));check(!std::memcmp(expected.data(),g_ram,kRamSize));return native;
 };
 for(unsigned i=0;i<512;++i){auto c=state();if(i%4==0){for(unsigned r:{10,13,14,16,18,19})c.r[r].sd[0]=-32768;put(stack+12,-32768);put(stack+16,-32768);g_ram[seed]=g_ram[seed+1]=255;}if(i%4==1){c.r[18].sd[0]=-3667;c.r[19].sd[0]=7334;}run(c);}
 {auto c=state();c.r[25].d[0]=stack;c.r[8].d[0]=stack+64;run(c);}
 // Channels share advancing encryption state, but never prediction history.
 {auto c=state();c.budget=20000;for(unsigned i=0;i<8*36;++i)g_ram[input+i]=random();
  for(unsigned i=0;i<8;++i){g_ram[input+36*i]&=127;g_ram[input+36*i+18]&=127;c=run(c);c.r[15].sd[0]+=18;}}
 for(unsigned header:{0u,0x1fffu,0x7fffu})for(unsigned key:{0u,1u,32767u,65535u}){
  auto c=state();g_ram[input]=header>>8;g_ram[input+1]=header;g_ram[input+18]=header>>8;g_ram[input+19]=header;g_ram[seed]=key;g_ram[seed+1]=key>>8;run(c);}
 for(int budget:{-100,-1,0,1,52,53,100,1443,1635,1636,1637,20000}){auto c=state();c.budget=budget;run(c);}
 // Right end marker must retain original left-seed side effect on fallback.
 for(unsigned channel:{0u,18u})for(unsigned header:{0x8000u,0xffffu}){auto c=state();g_ram[input+channel]=header>>8;g_ram[input+channel+1]=header;run(c);}
 auto refuse=[&](Cpu c){auto saved=c;std::memcpy(before.data(),g_ram,kRamSize);check(!pair(c));check(!std::memcmp(&saved,&c,sizeof c));check(!std::memcmp(before.data(),g_ram,kRamSize));};
 auto c=state();g_watch_on=true;refuse(c);g_watch_on=false;
 for(unsigned r:{10u,13u,14u,16u,18u,19u}){auto d=c;d.r[r].sd[0]=32768;refuse(d);}
 for(unsigned r:{8u,25u})for(auto dest:{std::uint64_t(left+1),std::uint64_t(0x3c0418),std::uint64_t(0xa736c8),std::uint64_t(kRamSize-62),std::uint64_t(0x70000000),std::uint64_t(left+(1ull<<32)),std::uint64_t(input),std::uint64_t(seed)}){auto d=c;d.r[r].d[0]=dest;refuse(d);}
 {auto d=c;d.r[8].d[0]=left;refuse(d);d=c;d.r[15].d[0]=kRamSize-34;refuse(d);d=c;d.r[29].d[0]=kRamSize-112;refuse(d);d=c;d.budget=1635;refuse(d);}
 for(unsigned pointer:{stack+12,stack+16,input,left,right,0xa736c8u,0x3c0418u,kRamSize}){put(stack+112,pointer);refuse(c);}put(stack+112,seed);
 for(unsigned offset:{12u,16u}){put(stack+offset,32768);refuse(c);put(stack+offset,1);}
 g_ram[0x3c0418]^=1;refuse(c);g_ram[0x3c0418]^=1;g_ram[0xa736c8]^=1;refuse(c);g_ram[0xa736c8]^=1;
 std::cout<<"{\"cases\":"<<cases<<",\"checks\":"<<checks<<",\"native_blocks\":"<<native_pairs<<",\"preemptions\":"<<polls<<"}\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}
