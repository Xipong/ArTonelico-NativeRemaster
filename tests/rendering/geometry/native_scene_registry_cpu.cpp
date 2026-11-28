#include "at1_scene_registry.hpp"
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
std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on=false;std::uint32_t g_watch_base=0,g_watch_end=0;
unsigned polls=0,native_chunks=0;
bool preempt(Cpu&){++polls;return true;}
void watch_hit(unsigned,unsigned,const char*){throw std::runtime_error("unexpected watch");}
std::uint16_t slow_ld16(unsigned){throw std::runtime_error("unexpected device short");}
std::uint32_t slow_ld32(unsigned){throw std::runtime_error("unexpected device word read");}
void slow_st8(unsigned,std::uint8_t){throw std::runtime_error("unexpected device byte");}
void slow_st32(unsigned,std::uint32_t){throw std::runtime_error("unexpected device word write");}
void slow_st64(unsigned,std::uint64_t){throw std::runtime_error("unexpected device word");}
void slow_st128(unsigned,const Reg128&){throw std::runtime_error("unexpected device vector");}
inline void set32(Reg128&r,std::uint32_t v){r.sd[0]=static_cast<std::int32_t>(v);}
bool query(Cpu &c,unsigned offset){bool yes=at1_scene_registry::query(c,offset);native_chunks+=yes;return yes;}
}

#include "native_scene_registry_aot.inc"
int main(int argc,char**argv){try{
 using namespace ps2;unsigned checks=0,cases=0;
 auto check=[&](bool ok){++checks;if(!ok)throw std::runtime_error("scene check "+std::to_string(checks)+" case "+std::to_string(cases));};
 check(argc==2);std::ifstream file(argv[1],std::ios::binary);std::vector<std::uint8_t>elf((std::istreambuf_iterator<char>(file)),{});
 auto word=[&](unsigned p){std::uint32_t v;std::memcpy(&v,elf.data()+p,4);return v;};
 for(unsigned i=0;i<(elf[44]|unsigned(elf[45])<<8);++i){auto p=word(28)+i*32;if(word(p)!=1)continue;check(word(p+8)+word(p+16)<=kRamSize);std::memcpy(g_ram+word(p+8),elf.data()+word(p+4),word(p+16));}
 std::mt19937 random(0x1af104);std::vector<std::uint8_t>before(kRamSize);
 constexpr unsigned table=0xd11e20,base=0x1a00000,entry=0x1af104;
 Cpu last_initial{};
 auto run=[&](unsigned offset,int match,std::int64_t key,int budget,unsigned pattern){
  ++cases;std::fill_n(g_ram+table,120,0);
  for(unsigned i=0;i<30;++i){
   bool occupied=pattern==0 || (pattern==1 && i%2) || int(i)==match;
   if(!occupied)continue;
   auto pointer=base+i*512;store(g_ram+table+i*4,pointer);
   store(g_ram+pointer+offset,std::int16_t(int(i)==match?key:key^0x1234));
  }
  // Earlier duplicate wins; a later match must never override it.
  if(match>=0 && match<29 && pattern==0){auto p=ld32(table+(match+1)*4);store(g_ram+p+offset,std::int16_t(key));}
  Cpu original;auto *raw=reinterpret_cast<std::uint8_t*>(&original);for(unsigned i=0;i<sizeof original;++i)raw[i]=std::uint8_t(random());
  original.r[0]={};original.r[4].sd[0]=key;original.r[31].d[0]=0xdead0000;original.pc=offset==8?entry:entry+72;original.budget=budget;
  last_initial=original;Cpu native=original;unsigned turns=0;std::memcpy(before.data(),g_ram,kRamSize);
  do{
   auto old_polls=polls;original_aot::run(original);auto expected_polls=polls-old_polls;
   auto native_polls=polls;native_aot::run(native);check(polls-native_polls==expected_polls);
   check(!std::memcmp(&original,&native,sizeof(Cpu)));
   if(original.pc==0xdead0000)break;
   check(original.pc&kUnwind);original.pc&=~kUnwind;native.pc&=~kUnwind;
   original.budget=native.budget=1000;check(++turns<31);
  }while(true);
  check(!std::memcmp(before.data(),g_ram,kRamSize));
  if(match>=0 && key>=-32768 && key<=32767)check(original.r[2].d[0]==base+unsigned(match)*512);
  else check(original.r[2].d[0]==0);
 };
 const int budgets[]{-1,0,7,13,100,337,1000};
 for(unsigned offset:{8u,186u})for(int match=-1;match<30;++match)for(unsigned pattern=0;pattern<3;++pattern)
   for(int budget:{0,337})run(offset,match,match%2?-32768:32767,budget,pattern);
 for(unsigned offset:{8u,186u})for(auto key:{std::int64_t(-32768),std::int64_t(-1),std::int64_t(0),std::int64_t(32767),std::int64_t(65535),std::int64_t(0x100000000ull)})
   for(int budget:budgets)run(offset,key>=-32768 && key<=32767?0:-1,key,budget,0);
 check(native_chunks>100);
 // Invalid later records are not read after a valid earlier first match.
 for(unsigned offset:{8u,186u}){
  std::fill_n(g_ram+table,120,0);store(g_ram+table,base);store(g_ram+table+4,0xffffffffu);store(g_ram+base+offset,std::int16_t(-7));
  Cpu c{};c.budget=1000;c.r[4].sd[0]=-7;c.r[31].d[0]=0xdead0000;check(at1_scene_registry::query(c,offset));check(c.r[2].d[0]==base);
 }
 // Actual first-free and slot0 registration; mutation/removal must be visible
 // immediately. No native lookup cache outlives this call.
 std::fill_n(g_ram+table,120,0);
 for(unsigned slot=0;slot<3;++slot){Cpu c{};c.pc=slot?0x1aee28:0x1aee1c;c.budget=1000;c.r[4].d[0]=base+slot*512;c.r[31].d[0]=0xdead0000;
  lifecycle::register_actor(c);check(c.pc==0xdead0000);check(ld32(table+slot*4)==base+slot*512);
  store(g_ram+base+slot*512+8,std::int16_t(7));store(g_ram+base+slot*512+186,std::int16_t(-9));
 }
 for(unsigned offset:{8u,186u})for(unsigned first=0;first<3;++first){
  Cpu c{};c.budget=1000;c.r[4].sd[0]=offset==8?7:-9;c.r[31].d[0]=0xdead0000;
  check(at1_scene_registry::query(c,offset));check(c.r[2].d[0]==base+first*512);
  store(g_ram+base+first*512+offset,std::int16_t(3)); // live key mutation
 }
 for(unsigned first=0;first<3;++first){Cpu c{};c.budget=1000;c.r[4].d[0]=3;c.r[31].d[0]=0xdead0000;
  check(at1_scene_registry::query(c,8));check(c.r[2].d[0]==base+first*512);store(g_ram+table+first*4,0u);
 }
 // All failure modes leave every CPU byte, budget and RAM byte intact.
 for(unsigned fault=0;fault<9;++fault){std::fill_n(g_ram+table,120,0);store(g_ram+table,base);store(g_ram+base+8,std::int16_t(5));
  auto c=last_initial;c.r[4].d[0]=5;c.budget=1000;unsigned offset=8;auto code=g_ram[entry];
  if(fault==0)g_watch_on=true;
  if(fault==1)c.budget=0;
  if(fault==2)offset=9;
  if(fault==3)store(g_ram+table,0x80000000u|base);
  if(fault==4)store(g_ram+table,base+1);
  if(fault==5)store(g_ram+table,kRamSize-8);
  if(fault==6)store(g_ram+table,0x70000000u);
  if(fault==7)g_ram[entry]^=1;
  if(fault==8)store(g_ram+table,2u);
  auto saved=c;std::memcpy(before.data(),g_ram,kRamSize);check(!at1_scene_registry::query(c,offset));check(!std::memcmp(&c,&saved,sizeof c));check(!std::memcmp(before.data(),g_ram,kRamSize));g_watch_on=false;g_ram[entry]=code;
 }
 std::cout<<"{\"checks\":"<<checks<<",\"cases\":"<<cases<<",\"native_queries\":"<<native_chunks<<",\"game_launched\":false}\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
