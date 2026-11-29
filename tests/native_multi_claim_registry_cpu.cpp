#include "at1_native_packets.hpp"
#include <iostream>
#include <stdexcept>
using namespace at1::native_packets;
unsigned checks=0;
void check(bool b){++checks;if(!b)throw std::runtime_error("multi claim check "+std::to_string(checks));}
std::array<std::uint8_t,8192> bytes{};
auto packet(unsigned offset){return std::span<const std::uint8_t,80>(bytes.data()+offset,80);}
at1::native_ui::Canvas canvas(){at1::native_ui::Canvas c;c.width=c.height=2;c.rgba.assign(4,0x80ffffff);c.textured_state=true;c.texture_tail.rgbaq=0x80808080;c.texture_tail.xyz0=std::uint64_t(1728*16)|(std::uint64_t(1824*16)<<16);c.texture_tail.xyz1=std::uint64_t(1730*16)|(std::uint64_t(1826*16)<<16);return c;}
void stamp(unsigned offset){const std::array<std::uint64_t,3> h{0x8400000000008001ull,0xf5353160ull,0x156};std::memcpy(bytes.data()+offset,h.data(),24);}
void clean(){reset();ps2::scratch_revision::invalidate();bytes.fill(0);}
unsigned pending_count(unsigned bank){return pending[bank].size();}
unsigned queued_count(){unsigned n=0;for(const auto&q:queued)n+=bool(q);return n;}
int main(){try{
 for(unsigned bank:{0u,8192u}){
  clean();for(unsigned i=0;i<64;++i)stamp(i*80);
  for(unsigned i=64;i-->0;)check(stage(bank+i*80,packet(i*80),canvas()));
  check(pending_count(bank/8192)==64 && has_staged(bank) && !has_staged(bank^8192));
  // Same-address stage replaces, not another slot; no room refuses only new.
  check(stage(bank+80,packet(80),canvas()));stamp(5200);check(!stage(bank+5200,packet(5200),canvas()));
  Message m;check(seal(bank,bytes,m));check(m.claim_count==64 && valid_message(m));
  check(!pending_count(bank/8192) && !has_staged(bank) && queued_count()==64);check(m.packet.data()==bytes.data() && m.packet.size()==bytes.size());
  std::uint64_t previous=0;at1::native_ui::Canvas c;
  for(unsigned i=0;i<64;++i){check(m.claims[i].offset==i*80 && m.claims[i].qwc==5 && m.claims[i].token>previous);previous=m.claims[i].token;
   check(take(m.claims[i].token,packet(i*80),c));check(!take(m.claims[i].token,packet(i*80),c));}
  check(!queued_count());check(!seal(bank,bytes,m));
 }
 clean();for(unsigned i=0;i<64;++i){stamp(i*80);check(stage(i*80,packet(i*80),canvas()));}
 ps2::scratch_revision::written(0,1);stamp(5200);check(stage(5200,packet(5200),canvas()));check(pending_count(0)==64);
 Message m;check(seal(0,bytes,m));check(m.claim_count==64 && m.claims[0].offset==80);drop_message(m);check(!queued_count());
 // Identity mismatch is terminal for that claim only. Others survive.
 clean();stamp(0);stamp(80);check(stage(0,packet(0),canvas()));check(stage(80,packet(80),canvas()));bytes[30]^=1;
 check(seal(0,bytes,m));check(m.claim_count==1 && m.claims[0].offset==80);check(!pending_count(0));drop_message(m);
 // Overlapping source claims cannot both be emitted (first sorted wins).
 clean();stamp(0);stamp(48);check(stage(48,packet(48),canvas()));check(stage(0,packet(0),canvas()));
 check(seal(0,bytes,m));check(m.claim_count==1 && m.claims[0].offset==0);drop_message(m);
 // Bounds smaller than pending span consumes pending without issuing token.
 clean();stamp(80);check(stage(80,packet(80),canvas()));check(!seal(0,std::span(bytes).first(80),m));check(!pending_count(0));
 // Registry backpressure admits only remaining capacity, drops other pending.
 clean();stamp(0);for(unsigned i=0;i<63;++i){check(stage(0,packet(0),canvas()));check(seal(0,std::span(bytes).first(80),m));}
 stamp(80);check(stage(0,packet(0),canvas()));check(stage(80,packet(80),canvas()));check(seal(0,bytes,m));
 check(m.claim_count==1 && queued_count()==64 && !pending_count(0));check(stage(0,packet(0),canvas()));check(!seal(0,bytes,m));check(!pending_count(0));
 reset();check(!queued_count());
 // A retired token cannot consume a replacement in the same slot.
 clean();stamp(0);check(stage(0,packet(0),canvas()));check(seal(0,bytes,m));
 const auto retired=m.claims.front().token;drop(retired);
 for(unsigned i=1;i<=64;++i){check(stage(0,packet(0),canvas()));check(seal(0,bytes,m));if(i!=64)drop(m.claims.front().token);}
 const auto replacement=m.claims.front().token;
 check(replacement!=retired && (replacement&63)==(retired&63));
 at1::native_ui::Canvas remaining;
 check(!take(retired,packet(0),remaining));check(take(replacement,packet(0),remaining));
 // Both banks discarded; all entries, not just the first.
 for(unsigned b:{0u,8192u})for(unsigned i=0;i<8;++i){stamp(i*80);check(stage(b+i*80,packet(i*80),canvas()));}
 discard_pending();check(!pending_count(0) && !pending_count(1) && !has_staged(0) && !has_staged(8192));
 clean();stamp(0);stamp(80);check(stage(0,packet(0),canvas()));check(stage(80,packet(80),canvas()));check(seal(0,bytes,m));
 for(unsigned why=0;why<8;++why){auto bad=m;
  if(why==0)bad.claim_count=65;if(why==1)bad.claim_count=0;
  if(why==2)bad.claims[0].qwc=2;if(why==3)bad.claims[0].offset=1;
  if(why==4)bad.claims[1].offset=64;if(why==5)bad.claims[1].token=bad.claims[0].token;
  if(why==6)bad.qwc=513;if(why==7)bad.claims[0].token=0;
  check(!valid_message(bad));}
 // A claim cannot reach past the end from its offset or exceed the whole DMA.
 for(const auto qwc:{m.qwc,m.qwc+1}){
  auto bad=m;bad.claims[1].qwc=qwc;check(!valid_message(bad));
 }
 auto malformed=m;malformed.claim_count=0xffffffff;drop_message(malformed);check(!queued_count());
 // Saturation issues UINT64_MAX once and never recycles, including reset.
 clean();stamp(0);stamp(80);next_token=std::numeric_limits<std::uint64_t>::max();
 check(stage(0,packet(0),canvas()));check(stage(80,packet(80),canvas()));check(seal(0,bytes,m));
 check(m.claim_count==1 && m.claims[0].token==next_token && exhausted);reset();
 check(stage(0,packet(0),canvas()));check(!seal(0,bytes,m));check(!pending_count(0));
 std::cout<<"PASS "<<checks<<" multi-claim registry checks\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
