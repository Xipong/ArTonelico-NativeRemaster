#include "at1_native_music.hpp"
#include "ps2/memory.hpp"
#include <cassert>
#include <cstring>
#include <iostream>
#include <vector>
namespace ps2 {  alignas(16) std::uint8_t g_ram[kRamSize]{}; std::uint8_t g_spr[kScratchpadSize]{}; }
using namespace ps2;using namespace ps2::at1_native_music;
constexpr uint32_t H=0x1000,T=0x2000,D=0x3000,J=0x4000,SP=0x5000,HEAD=0x6000,L=0x8000,R=0xa000,INPUT=0xc000;
void w(uint32_t p,uint32_t v){std::memcpy(g_ram+p,&v,4);}void be(uint32_t p,uint32_t v){for(int i=0;i<4;++i)g_ram[p+i]=v>>(24-i*8);}
struct Context{bool fail=false,throwing=false;unsigned calls=0;};
bool provide(void*ctx,const ReplacementRequest&r){auto &x=*static_cast<Context*>(ctx);++x.calls;
 assert(r.archive==0&&r.member==17&&r.total_frames==64&&r.sample_rate==48000);
 if(r.phase==ReplacementPhase::Header){assert(r.original_header.size()>=24);return true;}
 for(auto &v:r.left)v=100;for(auto &v:r.right)v=-100;
 if(x.throwing)throw 1;return !x.fail;
}
Cpu setup(Context&ctx,unsigned headerBytes=64,unsigned version=4,bool witness=false,bool strict=false){std::memset(g_ram,0,sizeof(g_ram));
 if(witness) {
  assert(!configure_replacement({},nullptr));
  assert(configure_original_cue_witness(retail_sha256,17,strict));
 } else assert(configure_replacement(retail_sha256,provide,&ctx));
 disable_trace();
 w(H+4,T);w(T+4,D);w(T+8,0x7000);w(D+8,J);w(D+120,0x3a1728);w(D+124,T);w(D+128,0x398558);w(D+132,D);w(D+136,999);
 g_ram[D+12]=3;g_ram[D+13]=4;g_ram[D+14]=2;g_ram[D+15]=18;
 w(D+16,32);w(D+20,48000);w(D+24,64);w(D+80,2);w(D+84,18);w(D+88,32);
 w(D+92,L);w(D+96,4096);w(D+100,(R-L)/2);w(D+112,64);w(D+72,INPUT);
 w(J+12,3);w(J+16,2);w(J+20,2);w(J+24,INPUT);w(J+28,2);w(J+32,L);w(J+36,R);
 g_ram[HEAD]=0x80;g_ram[HEAD+3]=headerBytes-4;g_ram[HEAD+4]=3;g_ram[HEAD+5]=18;g_ram[HEAD+6]=4;g_ram[HEAD+7]=2;be(HEAD+8,48000);be(HEAD+12,64);g_ram[HEAD+18]=version;
 w(SP,HEAD);w(SP+4,headerBytes);Cpu c{};c.r[29].w[0]=SP;c.r[4].w[0]=H;c.r[5].w[0]=0;c.r[6].w[0]=17;
 replacement_observe(c,0x3aa378);c.r[31].w[0]=0x3aa408;replacement_observe(c,0x3a7968);
 c.r[16].w[0]=H;c.r[17].w[0]=0;c.r[18].w[0]=17;g_ram[H+1]=1;replacement_observe(c,0x3aa4a8);
 c.r[16].w[0]=T;replacement_observe(c,0x3a13d4);
 c.r[16].w[0]=0x7000;c.r[19].w[0]=T;c.r[18].w[0]=D;c.r[17].w[0]=headerBytes;replacement_observe(c,0x3a1608);
 assert((witness?original_cue_witness_stats().headers:replacement_stats().headers)==1);c.r[16].w[0]=D;return c;
}
void check_original_cue_witness() {
 Context ctx{};
 assert(!configure_original_cue_witness("wrong",17));
 assert(!configure_original_cue_witness(retail_sha256,0x80000000));
 assert(configure_replacement(retail_sha256,provide,&ctx));
 assert(!configure_original_cue_witness(retail_sha256,17));
 auto c=setup(ctx,40,4,true);
 assert(!configure_replacement(retail_sha256,provide,&ctx));
 assert(!configure_original_cue_witness(retail_sha256,17));
 // Right-only and left-only samples both count; a frame with both is counted once.
 w(L,0x01000017);w(R,0x0000ffff);
 w(R+62,0x626f0001);
 const auto before=c;
 const std::vector<uint8_t> ram(g_ram,g_ram+sizeof(g_ram));
 replacement_observe(c,0x399688);
 assert(!std::memcmp(&c,&before,sizeof(c)));
 assert(!std::memcmp(g_ram,ram.data(),sizeof(g_ram)));
 auto stats=original_cue_witness_stats();
 assert(stats.enabled&&stats.member==17&&stats.starts==1&&stats.headers==1);
 assert(stats.blocks==1&&stats.frames==32&&stats.nonzero_frames==3);
 assert(!stats.stops&&!stats.rejected&&!stats.invalidated&&!ctx.calls);
 assert(!replacement_stats().enabled&&!replacement_stats().frames);
 // Unrelated original cue without a shared owner cannot revoke this one.
 auto other=c;other.r[4].w[0]=0xb000;other.r[6].w[0]=18;
 replacement_observe(other,0x3aa378);
 c.r[31].w[0]=0;
 replacement_observe(c,0x3a7968);
 replacement_observe(c,0x399688);
 stats=original_cue_witness_stats();
 assert(stats.stops==1&&stats.frames==32&&!stats.rejected);
 disable_original_cue_witness();
 assert(!original_cue_witness_stats().enabled);
 for(int mode=0;mode<4;++mode) {
  c=setup(ctx,40,4,true);
  if(mode==0)invalidate_replacement_bindings();
  if(mode==1)w(J+36,L);
  if(mode==2) { auto reused=c;reused.r[6].w[0]=18;replacement_observe(reused,0x3aa378); }
  if(mode==3) { w(0xb000+4,T);replacement_observe(other,0x3aa378); }
  replacement_observe(c,0x399688);
  stats=original_cue_witness_stats();
  assert(stats.starts==1&&stats.headers==1&&!stats.blocks&&!stats.frames);
  assert((mode==0?stats.invalidated:stats.rejected)==1);
  disable_original_cue_witness();
 }
}
// A voice/effect start must not inherit the previous music member's catalog
// provider just because the CRI pool reuses its transport, decoder, or job.
void check_foreign_archive_start() {
 constexpr uint32_t H2=0x10000,T2=0x11000,D2=0x12000,J2=0x13000;
 for(bool full:{false,true})for(unsigned shared=0;shared!=4;++shared) {
  Context ctx{};auto c=setup(ctx);
  if(full)for(unsigned i=0;i<3;++i) {
   const uint32_t h=0x20000+i*0x1000;
   w(h+4,h+0x200);w(h+0x204,h+0x400);w(h+0x408,h+0x600);
   auto start=c;start.r[4].w[0]=h;start.r[5].w[0]=0;start.r[6].w[0]=20+i;
   replacement_observe(start,0x3aa378); // unrelated pending starts occupy the remaining slots
  }
  w(H2+4,shared==1?T:T2);w(T2+4,shared==2?D:D2);w(D2+8,shared==3?J:J2);
  auto voice=c;voice.r[4].w[0]=H2;voice.r[5].w[0]=1;voice.r[6].w[0]=17;
  replacement_observe(voice,0x3aa378);
  w(L,0x11111111);w(R,0x22222222);
  replacement_observe(c,0x399688);
  assert(ctx.calls==(shared?1u:2u));
  assert(replacement_stats().frames==(shared?0u:32u));
  int16_t l,r;std::memcpy(&l,g_ram+L,2);std::memcpy(&r,g_ram+R,2);
  assert(l==(shared?0x1111:100)&&r==(shared?0x2222:-100));
 }
}
void check_strict_original_adx() {
 Context ctx{};
 auto c=setup(ctx,40,4,true,true);
 auto stats=original_cue_witness_stats();
 assert(stats.enabled&&stats.require_native_adx&&stats.headers==1);
 Cpu decode{};
 decode.r[29].w[0]=SP;
 // Unrelated decoder job must see the exact ordinary guard refusal.
 w(SP+112,J+56);
 assert(!decode_adx_stereo_block(decode));
 assert(!decode_adx_stereo_pair(decode));
 assert(!original_cue_witness_stats().rejected);
 // A selected block can decline so inclusive native pairs and real scheduler
 // preemption can resume; a selected pair may not reenter the scalar kernel.
 w(SP+112,J+52);w(J+12,2);
 const auto before=decode;
 assert(!decode_adx_stereo_block(decode));
 try { decode_adx_stereo_pair(decode);assert(false); }
 catch(const std::runtime_error&) {}
 assert(!std::memcmp(&decode,&before,sizeof decode));
 assert(original_cue_witness_stats().rejected==1);
 disable_original_cue_witness();

 // Guard for alternate decoded paths: a completed selected job with no native
 // block/pair accounting cannot publish original PCM in this mode.
 c=setup(ctx,40,4,true,true);
 try { replacement_observe(c,0x399688);assert(false); }
 catch(const std::runtime_error&) {}
 assert(!original_cue_witness_stats().blocks&&original_cue_witness_stats().rejected==1);
 disable_original_cue_witness();

 // Starting an unrelated cue on the same game handle retires the old lease.
 c=setup(ctx,40,4,true,true);
 c.r[6].w[0]=18;
 replacement_observe(c,0x3aa378);
 assert(!decode_adx_stereo_pair(decode));
 assert(original_cue_witness_stats().rejected==1);
 disable_original_cue_witness();
}

int main(){Context ctx;auto c=setup(ctx);const auto before=c;
 replacement_observe(c,0x399688);assert(std::memcmp(&c,&before,sizeof c)==0);assert(replacement_stats().frames==32);
 int16_t sample;std::memcpy(&sample,g_ram+L,2);assert(sample==100);std::memcpy(&sample,g_ram+R,2);assert(sample==-100);
 // Actual original completion advances counters; next block is distinct.
 w(D+136,1031);w(T+64,32);w(D+112,32);w(D+104,32);w(J+32,L+64);w(J+36,R+64);
 replacement_observe(c,0x399688);assert(replacement_stats().frames==64);
 for(int mode=0;mode<7;++mode){ctx={};c=setup(ctx);
  if(mode==0)ctx.fail=true;if(mode==1)ctx.throwing=true;
  if(mode==2)w(J+36,L);if(mode==3)w(D+136,1000);
  if(mode==4)w(D+128,0x1234);if(mode==5)invalidate_replacement_bindings();
  if(mode==6){c.r[4].w[0]=H;c.r[31].w[0]=0;replacement_observe(c,0x3a7968);}

  replacement_observe(c,0x399688);assert(replacement_stats().frames==0);
  for(unsigned i=0;i<64;++i)assert(g_ram[L+i]==0&&g_ram[R+i]==0);
 }
 for(auto config: {std::pair{32u,3u},std::pair{36u,4u}}){ctx={};c=setup(ctx,config.first,config.second);replacement_observe(c,0x399688);assert(replacement_stats().frames==32);}
 assert(!configure_replacement("wrong",provide,&ctx));
 check_original_cue_witness();
 check_foreign_archive_start();
 check_strict_original_adx();
 std::cout<<"replacement staged atomic fallback, witnessed baseline, planar stereo and invalidation PASS\n";
}
