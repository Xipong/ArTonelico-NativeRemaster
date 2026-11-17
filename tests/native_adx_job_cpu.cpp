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
unsigned polls=0,mono_blocks=0,stereo_blocks=0;
bool preempt(Cpu&){++polls;return true;}
void watch_hit(unsigned,unsigned,const char*){throw std::runtime_error("unexpected watch");}
std::uint8_t slow_ld8(unsigned){throw std::runtime_error("unexpected device byte");}
std::uint16_t slow_ld16(unsigned){throw std::runtime_error("unexpected device halfword");}
std::uint32_t slow_ld32(unsigned){throw std::runtime_error("unexpected device word");}
void slow_st16(unsigned,std::uint16_t){throw std::runtime_error("unexpected device store");}
void set32(Reg128&r,std::uint32_t v){r.sd[0]=static_cast<std::int32_t>(v);}
bool mono_block(Cpu&c){const bool ok=at1_native_music::decode_adx_mono_block(c);mono_blocks+=ok;return ok;}
bool stereo_block(Cpu&c){const bool ok=at1_native_music::decode_adx_stereo_block(c);stereo_blocks+=ok;return ok;}
std::uint64_t slow_ld64(unsigned){throw std::runtime_error("unexpected device doubleword");}
void slow_st32(unsigned,std::uint32_t){throw std::runtime_error("unexpected device word store");}
void slow_st64(unsigned,std::uint64_t){throw std::runtime_error("unexpected device doubleword store");}

}
#include "native_adx_job_aot.inc"

// Exact 60-byte decoder job, verified by actual producer/caller code below.
struct Job {
 std::uint32_t reserved[3],phase,completed,channels,input,blocks,left,right;
 std::int16_t left_history[2],right_history[2],coefficients[2];
 std::uint16_t seed;
 std::int16_t multiplier,increment,reserved_tail;
};
static_assert(sizeof(Job)==60 && offsetof(Job,phase)==12 && offsetof(Job,seed)==52);
int main(int argc,char**argv) try {
 using namespace ps2;unsigned cases=0,checks=0;
 auto check=[&](bool ok){++checks;if(!ok)throw std::runtime_error("decode job check "+std::to_string(checks)+" case "+std::to_string(cases));};
 check(argc==2);std::ifstream f(argv[1],std::ios::binary);std::vector<std::uint8_t>elf((std::istreambuf_iterator<char>(f)),{});
 auto word=[&](unsigned p){std::uint32_t v;std::memcpy(&v,elf.data()+p,4);return v;};
 for(unsigned i=0;i<(elf[44]|unsigned(elf[45])<<8);++i){auto p=word(28)+i*32;if(word(p)!=1)continue;check(word(p+8)+word(p+16)<=kRamSize);std::memcpy(g_ram+word(p+8),elf.data()+word(p+4),word(p+16));}
 std::mt19937 random(519903);std::vector<std::uint8_t>before(kRamSize),expected(kRamSize);
 const unsigned job=0x1800000,input=0x1801000,left=0x1802000,right=0x1804000,stack=0x1810000,done=0x123456;
 auto scenario=[&](unsigned phase,unsigned channels,unsigned blocks,int marker,int budget){
  ++cases;Job j{};j.phase=phase;j.completed=0xdeadbeef;j.channels=channels;j.input=input;j.blocks=blocks;j.left=left;j.right=right;
  for(auto*p:{j.left_history,j.right_history,j.coefficients})for(unsigned i=0;i<2;++i)p[i]=std::int16_t(random());
  j.seed=random();j.multiplier=std::int16_t(random());j.increment=std::int16_t(random());
  std::memcpy(g_ram+job,&j,sizeof j);
  for(unsigned i=0;i<32*18;++i)g_ram[input+i]=random();
  for(unsigned i=0;i<32;++i)g_ram[input+18*i]&=127;
  if(marker>=0)g_ram[input+18*unsigned(marker)]|=128;
  for(unsigned i=0;i<4096;++i){g_ram[left+i]=random();g_ram[right+i]=random();}
  st32(0x8fb3e4,0);st32(0x8e1100,0);
  Cpu a;auto*p=reinterpret_cast<std::uint8_t*>(&a);for(unsigned i=0;i<sizeof a;++i)p[i]=random();a.r[0]={};a.r[4].d[0]=job;a.r[29].d[0]=stack;a.r[31].d[0]=done;a.budget=budget;a.pc=0x3ac180;
  auto b=a;std::memcpy(before.data(),g_ram,kRamSize);auto count=polls;
  original::unit_00AB(a,13,0);auto expected_polls=polls-count;
  std::memcpy(expected.data(),g_ram,kRamSize);std::memcpy(g_ram,before.data(),kRamSize);count=polls;
  native::unit_00AB(b,13,0);check(polls-count==expected_polls);
  if(std::memcmp(&a,&b,sizeof a)){for(unsigned r=0;r<32;++r)if(std::memcmp(&a.r[r],&b.r[r],16))std::cerr<<"r"<<r<<" "<<a.r[r].sd[0]<<" "<<b.r[r].sd[0]<<'\n';std::cerr<<"budget "<<a.budget<<" "<<b.budget<<'\n';}
  check(!std::memcmp(&a,&b,sizeof a));check(!std::memcmp(expected.data(),g_ram,kRamSize));
  if(budget==1000000){check(b.pc==done);check(ld32(job+12)==((phase==1||phase==2)?3:phase));}
  if((phase==1||phase==2)&&marker<0&&budget==1000000){check(ld32(job+16)==blocks);if(channels==2)check(ld32(0x8e1100)==(blocks&1));}
 };
 for(unsigned phase:{0u,1u,2u,3u,4u})for(unsigned channels:{1u,2u})for(unsigned blocks:{0u,1u,2u,3u,4u,8u,32u})for(int marker:{-1,0,int(blocks?blocks-1:0)})scenario(phase,channels,blocks,marker,1000000);
 for(unsigned channels:{1u,2u})for(unsigned blocks:{2u,8u})for(int budget:{0,500,1000,1700,3000})scenario(1,channels,blocks,-1,budget);
 std::cout<<"{\"cases\":"<<cases<<",\"checks\":"<<checks<<",\"native_mono_blocks\":"<<mono_blocks<<",\"native_stereo_blocks\":"<<stereo_blocks<<",\"preemptions\":"<<polls<<"}\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}
