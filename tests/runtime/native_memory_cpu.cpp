#include "../fixtures/ram_probe.hpp"
#include "at1_native_memory.hpp"
#include "ps2/memory.hpp"
#include "ps2/mmi.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>
#include <vector>
namespace ps2 {
std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};

unsigned polls=0,native_entries=0;
struct Effect {
 char kind{};unsigned address{},bytes{},previous{};
 std::array<std::uint64_t,2> value{};
 std::array<std::uint8_t,sizeof(Cpu)> cpu{};
 bool operator==(const Effect&)const=default;
};
std::vector<Effect> effects;
Cpu *observed=nullptr;
bool routed=false,answer=true;
unsigned throw_effect=0,refill_polls=0;
void observe(char kind,unsigned address,unsigned bytes,std::uint64_t lo=0,std::uint64_t hi=0) {
 if(!observed)return;
 Effect e{};e.kind=kind;e.address=address;e.bytes=bytes;e.value={lo,hi};
 if(address<kRamSize)e.previous=g_ram[address];
 std::memcpy(e.cpu.data(),observed,sizeof(Cpu));effects.push_back(e);
 if(throw_effect&&effects.size()==throw_effect)throw std::runtime_error("injected memory callback");
}
bool preempt(Cpu&c){++polls;observe('P',c.pc,0);if(refill_polls){--refill_polls;c.budget=23;return false;}return answer;}
void slow_st8(unsigned a,std::uint8_t v){if(!routed)throw std::runtime_error("unexpected device byte");observe('S',a,1,v);}
void slow_st64(unsigned a,std::uint64_t v){if(!routed)throw std::runtime_error("unexpected device word");observe('S',a,8,v);}
void slow_st128(unsigned a,const Reg128&v){if(!routed)throw std::runtime_error("unexpected device vector");observe('S',a,16,v.d[0],v.d[1]);}
inline void set32(Reg128&r,std::uint32_t v){r.sd[0]=static_cast<std::int32_t>(v);}
void fill(Cpu &c,at1_native_memory::Continuation from){++native_entries;at1_native_memory::fill(c,from);}
}
#include "native_memory_aot.inc"
int main(int argc,char**argv){try{
 using namespace ps2;unsigned checks=0,cases=0;
 auto check=[&](bool ok){++checks;if(!ok)throw std::runtime_error("memory check "+std::to_string(checks)+" case "+std::to_string(cases));};
 check(argc==2);std::ifstream file(argv[1],std::ios::binary);std::vector<std::uint8_t>elf((std::istreambuf_iterator<char>(file)),{});
 auto word=[&](unsigned p){std::uint32_t v;std::memcpy(&v,elf.data()+p,4);return v;};
 for(unsigned i=0;i<(elf[44]|unsigned(elf[45])<<8);++i){auto p=word(28)+i*32;if(word(p)!=1)continue;check(word(p+8)+word(p+16)<=kRamSize);std::memcpy(g_ram+word(p+8),elf.data()+word(p+4),word(p+16));}
 std::mt19937 random(55);std::vector<std::uint8_t>before(kRamSize),expected(kRamSize);
 const unsigned lengths[]{0,1,7,8,15,16,31,32,33,63,64,65,256,964,4096,8193};
 const int budgets[]{-1,0,1,6,7,8,14,21,100000};
 auto run=[&](unsigned pointer,unsigned length,int budget,unsigned byte){
  ++cases;std::fill_n(g_ram+pointer,length,std::uint8_t(byte^0x55));
  Cpu original;auto *raw=reinterpret_cast<std::uint8_t*>(&original);for(unsigned i=0;i<sizeof original;++i)raw[i]=std::uint8_t(random());
  original.r[0]={};original.r[4].d[0]=pointer;original.r[5].d[0]=byte;original.r[6].d[0]=length;original.r[31].d[0]=0xdead0000;original.pc=0x3d5b7c;original.budget=budget;
  Cpu native=original;unsigned turns=0;
  do {
   std::memcpy(before.data(),g_ram,kRamSize);auto old_polls=polls;original_aot::run(original);auto expected_polls=polls-old_polls;
   std::memcpy(expected.data(),g_ram,kRamSize);std::memcpy(g_ram,before.data(),kRamSize);
   auto native_polls=polls;native_aot::run(native);check(polls-native_polls==expected_polls);
   check(!std::memcmp(&original,&native,sizeof(Cpu)));check(!std::memcmp(expected.data(),g_ram,kRamSize));
   if(original.pc==0xdead0000)break;
   check(original.pc&kUnwind);original.pc&=~kUnwind;native.pc&=~kUnwind;
   original.budget=native.budget=int(4096+random()%8192);check(++turns<1000);
  }while(true);
  check(original.r[2].d[0]==pointer);check(std::all_of(g_ram+pointer,g_ram+pointer+length,[&](auto v){return v==std::uint8_t(byte);}));
 };
 for(unsigned offset=0;offset<16;++offset)for(auto length:lengths)run(0x1a00000+offset,length,budgets[random()%std::size(budgets)],random());
 for(auto budget:budgets)for(unsigned length:{64u,256u,8192u})run(0x1a00000,length,budget,random());
 for(unsigned length:{0u,1u,31u,32u,64u,256u})run(kRamSize-length,length,100000,random());
 check(native_entries>=cases);
 Cpu c{};c.budget=100;c.r[7].d[0]=0x1a00000;c.r[6].d[0]=1024;std::memset(&c.r[8],0xa5,16);
 auto valid=c;check(at1_native_memory::fill_blocks(c)>0);
 constexpr unsigned deferred_pixel=0x1b00000;
 bool materialized=false;
 publish_ram_probe(deferred_pixel,1,[&](std::uint8_t *bytes){*bytes=0x71;materialized=true;});
 c=valid;const auto filled=at1_native_memory::fill_blocks(c)*32;
 check(filled>0 && !materialized);
 check(std::all_of(g_ram+valid.r[7].w[0],g_ram+valid.r[7].w[0]+filled,
                   [](std::uint8_t byte){return byte==0xa5;}));
 check(ld8(deferred_pixel)==0x71 && materialized);
 for(unsigned fault=1;fault<9;++fault){c=valid;auto code=g_ram[0x3d5bb8];

  if(fault==1)c.budget=6;
  if(fault==2)c.r[7].d[0]=0x3d5bb0;
  if(fault==3)c.r[7].d[0]|=0x100000000ull;
  if(fault==4)c.r[7].d[0]++;
  if(fault==5)c.r[6].d[0]=32;
  if(fault==6)c.r[6].d[0]=kRamSize;
  if(fault==7)c.r[8].b[15]^=1;
  if(fault==8)g_ram[0x3d5bb8]^=1;
  auto saved=c;std::memcpy(before.data(),g_ram,kRamSize);check(!at1_native_memory::fill_blocks(c));check(!std::memcmp(&c,&saved,sizeof c));check(!std::memcmp(before.data(),g_ram,kRamSize));g_ram[0x3d5bb8]=code;
 }
 unsigned routed_cases=0,continuations=0;
 const auto run_routed=[&](Cpu initial,bool preempt_result,unsigned refill,unsigned fail_at){
  ++routed_cases;Cpu original=initial,native=initial;unsigned turns=0;
  routed=true;answer=preempt_result;throw_effect=fail_at;
  do {
   std::array<std::uint8_t,kScratchpadSize> spr_before{},spr_expected{};
   std::memcpy(before.data(),g_ram,kRamSize);std::memcpy(spr_before.data(),g_spr,kScratchpadSize);
   observed=&original;effects.clear();refill_polls=refill;bool old_threw=false;
   try{original_aot::run(original);}catch(const std::runtime_error&e){check(std::string(e.what())=="injected memory callback");old_threw=true;}
   const auto expected_effects=effects;const auto expected_refill=refill_polls;
   std::memcpy(expected.data(),g_ram,kRamSize);std::memcpy(spr_expected.data(),g_spr,kScratchpadSize);
   std::memcpy(g_ram,before.data(),kRamSize);std::memcpy(g_spr,spr_before.data(),kScratchpadSize);
   observed=&native;effects.clear();refill_polls=refill;bool native_threw=false;
   try{native_aot::run(native);}catch(const std::runtime_error&e){check(std::string(e.what())=="injected memory callback");native_threw=true;}
   check(old_threw==native_threw);check(effects==expected_effects);check(refill_polls==expected_refill);
   check(!std::memcmp(&original,&native,sizeof(Cpu)));check(!std::memcmp(g_ram,expected.data(),kRamSize));
   check(!std::memcmp(g_spr,spr_expected.data(),kScratchpadSize));
   if(old_threw||original.pc==0xdead0000u)break;
   check(original.pc&kUnwind);++continuations;
   // A serialized CPU image is the whole resume state; no native session is
   // carried over. Resume before its remaining stores with a fresh budget.
   Cpu restored;std::memcpy(&restored,&native,sizeof(Cpu));native=restored;
   original.pc&=~kUnwind;native.pc&=~kUnwind;original.budget=native.budget=41;
   check(++turns<1000);
  }while(true);
  observed=nullptr;routed=false;throw_effect=refill_polls=0;
 };
 const auto entry=[&](unsigned address,unsigned length,int budget){
  Cpu c{};auto *p=reinterpret_cast<std::uint8_t*>(&c);for(unsigned i=0;i<sizeof c;++i)p[i]=std::uint8_t(random());
  c.r[0]={};c.r[4].d[0]=address;c.r[5].d[0]=0x1a5;c.r[6].d[0]=length;c.r[31].d[0]=0xdead0000u;
  c.pc=0x3d5b7c;c.budget=budget;return c;
 };
 for(unsigned address:{0x1800000u,0x1800001u,0x70000100u,0x10008000u})
  for(unsigned length:{0u,1u,7u,8u,16u,31u,32u,33u,63u,64u,95u,257u})
   run_routed(entry(address,length,0),true,0,0);
 for(unsigned address:{0x1800000u,0x1800001u,0x70000100u,0x10008000u})
  for(bool returns:{false,true})run_routed(entry(address,95,-1),returns,returns?2u:0u,0);
 // A retail stack-buffer fill can cross onto a watched page. Compare the
 // byte values and the CPU image at every notification to the generated AOT.
 constexpr unsigned watched = 0x1801000;
 scene_source::world_write_observer.store([](unsigned address,unsigned bytes) {
     observe('W',address,bytes);
 });
 scene_registry_revision::watch_world_page(watched >> ram_write_pages::shift, true);
 for (unsigned address : {watched - 63, watched + 1})
     run_routed(entry(address,254,20000),true,0,0);
 scene_registry_revision::watch_world_page(watched >> ram_write_pages::shift, false);
 scene_source::world_write_observer.store(nullptr);
 for(unsigned fail_at:{1u,2u,3u,4u})
  for(unsigned address:{0x1800000u,0x10008000u})run_routed(entry(address,65,0),true,0,fail_at);
 // Resume the original 8-byte tail AFTER its previous delay-slot write.
 // Distinct input and current cursors prevent an accidental fresh restart
 // from passing just because both happen to point at the same destination.
 for(unsigned address:{0x1800000u,0x70000100u,0x10008000u})
  for(unsigned remaining:{8u,16u,24u}){
   auto c=entry(0x1400010,remaining,0);c.pc=0x3d5bdc;c.r[7].d[0]=address;c.r[3].d[0]=0x0123456789abcdefull;
   run_routed(c,true,0,0);
  }
 check(continuations>40);
 std::cout<<"{\"checks\":"<<checks<<",\"cases\":"<<cases<<",\"native_entries\":"<<native_entries
          <<",\"routed_cases\":"<<routed_cases<<",\"ordered_effects_equal\":true,\"serialized_continuations_equal\":true,\"game_launched\":false}\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
