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
#include "native_adx_scheduler_aot.inc"

// Exact 60-byte decoder job, verified by actual producer/caller code below.
struct Job {
 std::uint32_t reserved[3],phase,completed,channels,input,blocks,left,right;
 std::int16_t left_history[2],right_history[2],coefficients[2];
 std::uint16_t seed;
 std::int16_t multiplier,increment,reserved_tail;
};
static_assert(sizeof(Job)==60 && offsetof(Job,phase)==12 && offsetof(Job,seed)==52);
int main(int argc,char**argv) try {
 using namespace ps2;
 auto check=[](bool ok){if(!ok)throw std::runtime_error("real scheduler check");};
 check(argc==2);std::ifstream f(argv[1],std::ios::binary);std::vector<std::uint8_t>elf((std::istreambuf_iterator<char>(f)),{});
 auto word=[&](unsigned p){std::uint32_t v;std::memcpy(&v,elf.data()+p,4);return v;};
 for(unsigned i=0;i<(elf[44]|unsigned(elf[45])<<8);++i){auto p=word(28)+i*32;if(word(p)!=1)continue;check(word(p+8)+word(p+16)<=kRamSize);std::memcpy(g_ram+word(p+8),elf.data()+word(p+4),word(p+16));}
 struct Record{int h[4],coef[2];std::vector<unsigned char> data;};
 std::vector<Record> records;unsigned id;std::string hex;
 while(std::cin>>id){check(id==records.size());Record r;for(auto &v:r.h)std::cin>>v;for(auto &v:r.coef)std::cin>>v;std::cin>>hex;check(hex.size()==8*36*2);for(unsigned i=0;i<hex.size();i+=2)r.data.push_back(std::stoul(hex.substr(i,2),nullptr,16));records.push_back(r);}
 check(records.size()==121);
 std::vector<unsigned char> before(kRamSize),expected(kRamSize);unsigned cases=0,decoded=0;
 const unsigned jobs=0x8e1108,stack=0x1f00000,done=0x123456;
 for(unsigned base=0;base<121;base+=16)for(unsigned mode=0;mode<3;++mode){
  unsigned active=std::min(16u,121-base);
  std::memset(g_ram+jobs,0,16*60);
  for(unsigned slot=0;slot<16;++slot){
   Job j{};j.reserved[0]=slot<active?1:0;j.phase=1;j.channels=2;j.blocks=16;j.completed=0xdeadbeef;
   j.input=0x1800000+slot*0x4000;j.left=j.input+0x1000;j.right=j.input+0x2000;
   if(slot<active){const auto&r=records[base+slot];j.left_history[0]=r.h[0];j.left_history[1]=r.h[1];j.right_history[0]=r.h[2];j.right_history[1]=r.h[3];j.coefficients[0]=r.coef[0];j.coefficients[1]=r.coef[1];std::memcpy(g_ram+j.input,r.data.data(),r.data.size());}
   if(mode==1){j.reserved[0]=(slot%4==0)?0:1;j.phase=slot%4;}
   if(slot>=active)j.reserved[0]=0;
   std::memcpy(g_ram+jobs+slot*60,&j,sizeof j);std::memset(g_ram+j.left,0xa5,512);std::memset(g_ram+j.right,0x5a,512);
  }
  st32(0x8fb3e4,0);st32(0x8e1100,0);
  Cpu a{};a.r[29].d[0]=stack;a.r[31].d[0]=done;a.budget=mode==2?500:10000000;a.pc=0x3ac278;auto b=a;
  std::memcpy(before.data(),g_ram,kRamSize);auto poll=polls;
  original::unit_00AB(a,18,0);const auto expected_polls=polls-poll;
  std::memcpy(expected.data(),g_ram,kRamSize);std::memcpy(g_ram,before.data(),kRamSize);poll=polls;
  native::unit_00AB(b,18,0);
  check(polls-poll==expected_polls);check(!std::memcmp(&a,&b,sizeof a));check(!std::memcmp(expected.data(),g_ram,kRamSize));
  if(mode!=2){check(b.pc==done&&b.r[29].w[0]==stack);
   for(unsigned slot=0;slot<16;++slot){const auto*j=reinterpret_cast<const Job*>(before.data()+jobs+slot*60);const bool runs=j->reserved[0]==1&&(j->phase==1||j->phase==2);check(ld32(jobs+slot*60+12)==(runs?3:j->phase));check(ld32(jobs+slot*60+16)==(runs?16:j->completed));decoded+=runs;
    if(!runs){check(!std::memcmp(before.data()+j->left,g_ram+j->left,512));check(!std::memcmp(before.data()+j->right,g_ram+j->right,512));}
   }
  }else check(expected_polls>0&&b.pc!=done);
  ++cases;
 }
 check(stereo_blocks>0&&mono_blocks==0&&decoded>=121);
 std::cout<<"{\"tracks\":121,\"cases\":"<<cases<<",\"completed_jobs\":"<<decoded<<",\"native_blocks\":"<<stereo_blocks<<"}\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}
