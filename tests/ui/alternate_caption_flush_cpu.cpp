#include "ps2/cpu.hpp"
#include "ps2/system.hpp"
#include "at1_atlas_dma.hpp"
#include <map>
#include <vector>
#include <cstring>
#include <iostream>
#include <stdexcept>
using namespace ps2;
std::map<unsigned,std::uint8_t> ram;
std::vector<unsigned> calls;
bool pending=false, instrumented=false, seal_enabled=true;
unsigned claims=0, drops=0, yield_call=0, call_index=0;
void check(bool b){if(!b)throw std::runtime_error("alternate flush lifecycle");}
std::uint64_t ld64(unsigned a){std::uint64_t v=0;for(unsigned i=0;i<8;++i)v|=std::uint64_t(ram[a+i])<<(8*i);return v;}
unsigned ld32(unsigned a){return unsigned(ld64(a));}
void st64(unsigned a,std::uint64_t v){for(unsigned i=0;i<8;++i)ram[a+i]=std::uint8_t(v>>(8*i));}
void st32(unsigned a,unsigned v){for(unsigned i=0;i<4;++i)ram[a+i]=std::uint8_t(v>>(8*i));}
void set32(Reg128&r,unsigned v){r.sd[0]=static_cast<std::int32_t>(v);}
namespace at1::native_packets {void discard_pending(){pending=false;++drops;}}
namespace ps2::at1_qmap_atlas {
void arm(unsigned display,unsigned qwc) { atlas_dma::scratch_cells::arm(display,::ld32(display+4),qwc); }
void discard_pending() { check(!atlas_dma::scratch_cells::has_pending()); }
}
namespace ps2 { Options g_options{}; }
namespace ps2::at1_qmap_atlas {
bool finish_empty(const Cpu &,unsigned,bool) {
    // This caption-only lifecycle observer has no Qmap producer. Its real
    // source/transport counterpart is exercised by qmap_atlas_transport.inc.
    check(!atlas_dma::scratch_cells::has_pending());return false;
}
}
constexpr unsigned kMaxDepth=192;
void helper(Cpu&c,unsigned id){
 calls.push_back(id);++call_index;
 if(instrumented && id==239 && seal_enabled && pending){pending=false;++claims;}
 c.pc=c.r[31].w[0];
 // A helper can unwind before reaching its own return: preserve the return PC
 // in the fixture so we can resume exactly the extracted caller continuation.
 if(call_index==yield_call)c.pc=0xfeed0000;
}
void unit_008F(Cpu&c,unsigned id,unsigned){helper(c,id);}
void unit_008B(Cpu&c,unsigned id,unsigned){helper(c,id);}
void unit_0011(Cpu&c,unsigned id,unsigned){helper(c,id);}
void unit_000E(Cpu&c,unsigned id,unsigned){helper(c,id);}
// ACTUAL_ALTERNATE_FLUSH
int main(){try{
 unsigned cases=0;
 struct Flush {
  unsigned start, following_dma, join;
  void (*old)(Cpu&,unsigned);
  void (*next)(Cpu&,unsigned);
 };
 const Flush routes[] = {{0x106a0c,0x106a90,0x106a90,original_frame,native_frame},
                          {0x106b6c,0x106bf0,0x106bf4,original_battle,native_battle}};
 for(const auto &route : routes)
 for(unsigned bank=0;bank<2;++bank)for(unsigned mode=0;mode<4;++mode)for(unsigned stop=0;stop<=6;++stop){
  ++cases;ram.clear();calls.clear();const unsigned ctx=0x1700000,gp=0xa7ea70;
  st32(ctx+48,mode==1?0:30);st32(ctx+100,mode==2?0xffffffff:0);
  st32(ctx+64,bank);st32(ctx+4,0x70000000+bank*8192);st32(ctx,0x700001e0+bank*8192);
  st32(gp-32400+bank*4,0x80000000+bank*8192);st32(0xade670+816,0x1000a000);
  Cpu initial{};initial.r[4].d[0]=ctx;initial.r[28].d[0]=gp;initial.r[29].d[0]=0x1800000;initial.r[31].d[0]=0x123456;initial.budget=10000;
  const auto before=ram;
  auto run=[&](bool enabled){
   ram=before;calls.clear();pending=true;claims=drops=call_index=0;instrumented=enabled;seal_enabled=mode!=3;yield_call=stop;
   Cpu c=initial;unsigned entry=route.start;
   for(unsigned n=0;n<2;++n){
    (enabled ? route.next : route.old)(c,entry);
    if(c.pc!=0xfeed0000)break;
    entry=c.r[31].w[0];yield_call=0;
    if(enabled){
     if(entry<route.following_dma)check(pending && drops==0 && claims==0);
     if(entry==route.following_dma)check(drops==0 && pending==(mode==3));
     if(entry>route.join)check(!pending && drops==1);
    }
    if(entry==0x106a98)break; // outside the frame-flush slice
   }
   return c;
  };
  const auto old=run(false);const auto original_ram=ram;const auto original_calls=calls;
  const auto current=run(true);
  check(!std::memcmp(&old,&current,sizeof old));check(ram==original_ram && calls==original_calls);
  check(!pending && drops==1 && claims==(mode==0?1u:0u));
  // A repeat DMA at the terminal cannot resurrect an unconsumed/consumed entry.
  const auto prior=claims;helper(initial,239);check(claims==prior);
 }
 std::cout<<"PASS "<<cases<<" actual alternate-flush cases; CPU/RAM/call trace identical; no replay\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
