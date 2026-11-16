#include "at1_native_memory.hpp"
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
void slow_st8(unsigned,std::uint8_t){throw std::runtime_error("unexpected device byte");}
void slow_st64(unsigned,std::uint64_t){throw std::runtime_error("unexpected device word");}
void slow_st128(unsigned,const Reg128&){throw std::runtime_error("unexpected device vector");}
inline void set32(Reg128&r,std::uint32_t v){r.sd[0]=static_cast<std::int32_t>(v);}
unsigned fill(Cpu &c){auto n=at1_native_memory::fill_blocks(c);native_chunks+=n;return n;}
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
 check(native_chunks>1000);
 Cpu c{};c.budget=100;c.r[7].d[0]=0x1a00000;c.r[6].d[0]=1024;std::memset(&c.r[8],0xa5,16);
 auto valid=c;check(at1_native_memory::fill_blocks(c)>0);
 for(unsigned fault=0;fault<9;++fault){c=valid;auto code=g_ram[0x3d5bb8];
  if(fault==0)g_watch_on=true;
  if(fault==1)c.budget=6;
  if(fault==2)c.r[7].d[0]=0x3d5bb0;
  if(fault==3)c.r[7].d[0]|=0x100000000ull;
  if(fault==4)c.r[7].d[0]++;
  if(fault==5)c.r[6].d[0]=32;
  if(fault==6)c.r[6].d[0]=kRamSize;
  if(fault==7)c.r[8].b[15]^=1;
  if(fault==8)g_ram[0x3d5bb8]^=1;
  auto saved=c;std::memcpy(before.data(),g_ram,kRamSize);check(!at1_native_memory::fill_blocks(c));check(!std::memcmp(&c,&saved,sizeof c));check(!std::memcmp(before.data(),g_ram,kRamSize));g_watch_on=false;g_ram[0x3d5bb8]=code;
 }
 std::cout<<"{\"checks\":"<<checks<<",\"cases\":"<<cases<<",\"native_chunks\":"<<native_chunks<<",\"game_launched\":false}\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
