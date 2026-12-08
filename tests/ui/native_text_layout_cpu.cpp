#include "at1_text_layout.hpp"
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

unsigned polls=0,native_chunks=0;
bool preempt(Cpu&){++polls;return true;}
std::uint16_t slow_ld16(unsigned){throw std::runtime_error("unexpected device read");}
void slow_st16(unsigned,std::uint16_t){throw std::runtime_error("unexpected device write");}
void breakpoint(Cpu&,unsigned){throw std::runtime_error("unexpected breakpoint");}
void slow_st8(unsigned,std::uint8_t){throw std::runtime_error("unexpected device byte");}
void slow_st64(unsigned,std::uint64_t){throw std::runtime_error("unexpected device word");}
void slow_st128(unsigned,const Reg128&){throw std::runtime_error("unexpected device vector");}
inline void set32(Reg128&r,std::uint32_t v){r.sd[0]=static_cast<std::int32_t>(v);}
bool reduce(Cpu &c){bool yes=at1_text_layout::reduce(c);native_chunks+=yes;return yes;}
}

#include "native_text_layout_aot.inc"
int main(int argc,char**argv){try{
 using namespace ps2;unsigned checks=0,cases=0;
 auto check=[&](bool ok){++checks;if(!ok)throw std::runtime_error("layout check "+std::to_string(checks)+" case "+std::to_string(cases));};
 check(argc==2);std::ifstream file(argv[1],std::ios::binary);std::vector<std::uint8_t>elf((std::istreambuf_iterator<char>(file)),{});
 auto word=[&](unsigned p){std::uint32_t v;std::memcpy(&v,elf.data()+p,4);return v;};
 for(unsigned i=0;i<(elf[44]|unsigned(elf[45])<<8);++i){auto p=word(28)+i*32;if(word(p)!=1)continue;check(word(p+8)+word(p+16)<=kRamSize);std::memcpy(g_ram+word(p+8),elf.data()+word(p+4),word(p+16));}
 std::mt19937 random(0x132d70);std::vector<std::uint8_t>before(kRamSize),expected(kRamSize);
 const int budgets[]{-1,0,1,26,27,44,45,100,899,900,100000};
 Cpu last_initial{};
 auto run=[&](unsigned object,unsigned count,int budget,unsigned mode){
  ++cases;for(unsigned i=0;i<174;++i)g_ram[object+i]=std::uint8_t(random());
  Cpu original;auto *raw=reinterpret_cast<std::uint8_t*>(&original);for(unsigned i=0;i<sizeof original;++i)raw[i]=std::uint8_t(random());
  original.r[0]={};original.r[16].d[0]=object;original.r[12].d[0]=0;original.r[10].d[0]=count-1;
  original.r[8].d[0]=mode==0?65535:mode==1?0:random()%65536;original.r[11].d[0]=100;
  if(mode==0){store(g_ram+object+24,std::uint16_t(65535));store(g_ram+object+28,std::uint16_t(65535));}
  if(mode==4){store(g_ram+object+24,std::uint16_t(0));store(g_ram+object+28,std::uint16_t(0));}
  if(mode==1)store(g_ram+object+26,std::uint16_t(0));
  if(mode==2)store(g_ram+object+26,std::uint16_t(65535));
  original.r[9].d[0]=ld16(object+26);original.pc=0x132d70;original.budget=budget;
  for(unsigned i=0;i<count;++i){
    if(mode==0 || mode==4 || (mode==2 && i%2))store(g_ram+object+130+i*2,std::uint16_t(0));
    if(mode==1)store(g_ram+object+90+i*2,std::uint16_t(65535));
  }
  last_initial=original;Cpu native=original;unsigned turns=0;
  do {
   std::memcpy(before.data(),g_ram,kRamSize);auto old_polls=polls;original_aot::run(original);auto expected_polls=polls-old_polls;
   std::memcpy(expected.data(),g_ram,kRamSize);std::memcpy(g_ram,before.data(),kRamSize);
   auto native_polls=polls;native_aot::run(native);check(polls-native_polls==expected_polls);
   check(!std::memcmp(&original,&native,sizeof(Cpu)));check(!std::memcmp(expected.data(),g_ram,kRamSize));
   if(original.pc==0x132e24)break;
   check(original.pc==(0x132d70|kUnwind));original.pc&=~kUnwind;native.pc&=~kUnwind;
   original.budget=native.budget=10000;check(++turns<25);
  }while(true);
 };
 for(unsigned n=1;n<=20;++n)for(unsigned mode=0;mode<4;++mode)for(auto budget:budgets)run(0x1a00000,n,budget,mode);
 run(0x1a00000,20,10000,4);run(0x1a00000,1,27,4);
 run(kRamSize-174,20,10000,0);run(0x3e6d30,20,10000,0);
 check(native_chunks>100);
 {
  // A logical write to an actual width must be observed; an unrelated
  // later capture must not join merely because text layout borrows RAM.
  constexpr unsigned object=0x3e6d30, field=object+90, capture=0x1d00000;
  constexpr std::uint16_t pending_width=1234;
  auto initial=last_initial;
  initial.r[9].d[0]=ld16(object+26);
  auto original=initial,native=initial;
  std::array<std::uint8_t,174> input{},output{};
  std::memcpy(input.data(),g_ram+object,input.size());
  st16(field,pending_width);
  original_aot::run(original);
  std::memcpy(output.data(),g_ram+object,output.size());
  std::memcpy(g_ram+object,input.data(),input.size());
  bool width_joined=false,capture_joined=false;
  defer_ram_write(field,2,[&](std::uint8_t *dst){
      std::memcpy(dst,&pending_width,sizeof pending_width);width_joined=true;
  });
  defer_ram_write(capture,1,[&](std::uint8_t *dst){*dst=91;capture_joined=true;});
  native_aot::run(native);
  check(width_joined && !capture_joined);
  check(!std::memcmp(&original,&native,sizeof(Cpu)) && !std::memcmp(output.data(),g_ram+object,output.size()));
  check(*ram_access_range(capture,1)==91 && capture_joined);
 }
 // Failure is observationally inert, including budget, upper lanes and RAM.
 for(unsigned fault=1;fault<12;++fault){auto c=last_initial;c.r[16].d[0]=0x1a00000;c.budget=10000;
  c.r[9].d[0]=ld16(0x1a00000+26);auto code=g_ram[0x132d70];

  if(fault==1)c.budget=0;
  if(fault==2)c.r[16].d[0]=0x132d70;
  if(fault==3)c.r[16].d[0]|=0x100000000ull;
  if(fault==4)c.r[16].d[0]++;
  if(fault==5)c.r[10].d[0]=20;
  if(fault==6)c.r[16].d[0]=kRamSize-172;
  if(fault==7)c.r[12].d[0]=1;
  if(fault==8)g_ram[0x132d70]^=1;
  if(fault==9)c.r[11].d[0]=0;
  if(fault==10)c.r[8].d[0]=65536;
  if(fault==11)c.r[9].d[0]^=1;
  auto saved=c;std::memcpy(before.data(),g_ram,kRamSize);check(!at1_text_layout::reduce(c));
  check(!std::memcmp(&c,&saved,sizeof c));check(!std::memcmp(before.data(),g_ram,kRamSize));g_ram[0x132d70]=code;
 }
 std::cout<<"{\"checks\":"<<checks<<",\"cases\":"<<cases<<",\"native_reductions\":"<<native_chunks<<",\"game_launched\":false}\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
