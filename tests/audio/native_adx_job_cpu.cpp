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
 const unsigned strict_decoder=0x1822000;
 auto arm_strict=[&] {
  using namespace at1_native_music;
  const unsigned h=0x1820000,t=0x1821000,d=strict_decoder,sp=0x1823000,header=0x1824000,compressed=0x1825000;
  check(configure_original_cue_witness(retail_sha256,17,true));
  std::memset(g_ram+h,0,0x6000);
  st32(h+4,t);st32(t+4,d);st32(t+8,compressed);st32(d+8,job);
  st32(d+120,0x3a1728);st32(d+124,t);st32(d+128,0x398558);st32(d+132,d);
  g_ram[d+12]=3;g_ram[d+13]=4;g_ram[d+14]=2;g_ram[d+15]=18;
  st32(d+16,32);st32(d+20,48000);st32(d+24,128);st32(d+80,2);st32(d+84,18);st32(d+88,32);
  st32(d+72,input);st32(d+92,left);st32(d+96,4096);
  st32(d+100,(right-left)/2);st32(d+112,128);
  g_ram[header]=0x80;g_ram[header+3]=36;g_ram[header+4]=3;g_ram[header+5]=18;
  g_ram[header+6]=4;g_ram[header+7]=2;g_ram[header+10]=0xbb;g_ram[header+11]=0x80;
  g_ram[header+15]=128;g_ram[header+18]=4;
  st32(sp,header);st32(sp+4,40);Cpu c{};c.r[29].w[0]=sp;c.r[4].w[0]=h;c.r[6].w[0]=17;
  replacement_observe(c,0x3aa378);c.r[31].w[0]=0x3aa408;replacement_observe(c,0x3a7968);
  c.r[16].w[0]=h;c.r[18].w[0]=17;g_ram[h+1]=1;replacement_observe(c,0x3aa4a8);
  c.r[16].w[0]=t;replacement_observe(c,0x3a13d4);
  c.r[16].w[0]=compressed;c.r[19].w[0]=t;c.r[18].w[0]=d;c.r[17].w[0]=40;
  replacement_observe(c,0x3a1608);
  check(original_cue_witness_stats().headers==1);
 };
 unsigned strict_blocks=0,strict_pairs=0;
 auto scenario=[&](unsigned phase,unsigned channels,unsigned blocks,int marker,int budget,bool strict=false){
  ++cases;Job j{};j.phase=phase;j.completed=0xdeadbeef;j.channels=channels;j.input=input;j.blocks=blocks;j.left=left;j.right=right;
  for(auto*p:{j.left_history,j.right_history,j.coefficients})for(unsigned i=0;i<2;++i)p[i]=std::int16_t(random());
  j.seed=random();j.multiplier=std::int16_t(random());j.increment=std::int16_t(random());
  std::memcpy(g_ram+job,&j,sizeof j);
  for(unsigned i=0;i<32*18;++i)g_ram[input+i]=random();
  for(unsigned i=0;i<32;++i)g_ram[input+18*i]&=127;
  if(marker>=0)g_ram[input+18*unsigned(marker)]|=128;
  for(unsigned i=0;i<4096;++i){g_ram[left+i]=random();g_ram[right+i]=random();}
  st32(0x8fb3e4,0);st32(0x8e1100,0);
  if(strict)arm_strict();
  Cpu a;auto*p=reinterpret_cast<std::uint8_t*>(&a);for(unsigned i=0;i<sizeof a;++i)p[i]=random();a.r[0]={};a.r[4].d[0]=job;a.r[29].d[0]=stack;a.r[31].d[0]=done;a.budget=budget;a.pc=0x3ac180;
  auto b=a;std::memcpy(before.data(),g_ram,kRamSize);auto count=polls;
  original::unit_00AB(a,13,0);auto expected_polls=polls-count;
  std::memcpy(expected.data(),g_ram,kRamSize);std::memcpy(g_ram,before.data(),kRamSize);count=polls;
  native::unit_00AB(b,13,0);check(polls-count==expected_polls);
  if(std::memcmp(&a,&b,sizeof a)){for(unsigned r=0;r<32;++r)if(std::memcmp(&a.r[r],&b.r[r],16))std::cerr<<"r"<<r<<" "<<a.r[r].sd[0]<<" "<<b.r[r].sd[0]<<'\n';std::cerr<<"budget "<<a.budget<<" "<<b.budget<<'\n';}
  check(!std::memcmp(&a,&b,sizeof a));check(!std::memcmp(expected.data(),g_ram,kRamSize));
  if(budget==1000000){check(b.pc==done);check(ld32(job+12)==((phase==1||phase==2)?3:phase));}
  if((phase==1||phase==2)&&marker<0&&budget==1000000){check(ld32(job+16)==blocks);if(channels==2)check(ld32(0x8e1100)==(blocks&1));}
  if(strict) {
   if(budget==1000000) {
    // Use the same real nonempty accepted job, before original PCM leaves EE.
    Cpu completion{};completion.r[16].w[0]=strict_decoder;completion.r[29].w[0]=stack;
    at1_native_music::replacement_observe(completion,0x399688);
    const auto accepted=at1_native_music::original_cue_witness_stats();
    check(accepted.blocks==1&&accepted.frames==32&&accepted.nonzero_frames>0);
    check(!std::memcmp(expected.data(),g_ram,kRamSize));
   }
   const auto stats=at1_native_music::original_cue_witness_stats();
   strict_blocks+=stats.native_adx_blocks;strict_pairs+=stats.native_adx_pairs;
   check(!stats.rejected&&stats.native_adx_blocks*32+stats.native_adx_pairs*2>0);
   at1_native_music::disable_original_cue_witness();
  }
 };
 for(unsigned phase:{0u,1u,2u,3u,4u})for(unsigned channels:{1u,2u})for(unsigned blocks:{0u,1u,2u,3u,4u,8u,32u})for(int marker:{-1,0,int(blocks?blocks-1:0)})scenario(phase,channels,blocks,marker,1000000);
 for(unsigned channels:{1u,2u})for(unsigned blocks:{2u,8u})for(int budget:{0,500,1000,1700,3000})scenario(1,channels,blocks,-1,budget);
 scenario(1,2,2,-1,1000000,true);
 scenario(1,2,2,-1,1500,true);
 check(strict_blocks>0&&strict_pairs>0);
 std::cout<<"{\"cases\":"<<cases<<",\"checks\":"<<checks<<",\"native_mono_blocks\":"<<mono_blocks<<",\"native_stereo_blocks\":"<<stereo_blocks<<",\"strict_blocks\":"<<strict_blocks<<",\"strict_pairs\":"<<strict_pairs<<",\"preemptions\":"<<polls<<"}\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}
