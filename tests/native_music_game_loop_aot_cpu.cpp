// The fixture supplies decoded PCM and queue ownership, not invented playback.
// Completion, ring wrapping, job release and source accounting are original AOT.
#define main previous_game_source_main
#include "native_music_game_source_cpu.cpp"
#undef main
#include "ps2/mmi.hpp"
#include <vector>
#include <stdexcept>
namespace proof {
using namespace ps2;
void observe_loop(Cpu&,unsigned);
std::uint8_t ld8(unsigned);void st8(unsigned,std::uint8_t);
void unit_00A8(Cpu&,unsigned,unsigned);
constexpr unsigned kMaxDepth=64;
template<class U> U load(unsigned p){assert(p<=kRamSize-sizeof(U));U v;std::memcpy(&v,g_ram+p,sizeof v);return v;}
template<class U> void store(unsigned p,U v){assert(p<=kRamSize-sizeof(U));std::memcpy(g_ram+p,&v,sizeof v);}
auto ld16(unsigned p){return load<std::uint16_t>(p);}auto ld32(unsigned p){return load<std::uint32_t>(p);}auto ld64(unsigned p){return load<std::uint64_t>(p);}
void st16(unsigned p,std::uint16_t v){store(p,v);}void st32(unsigned p,std::uint32_t v){store(p,v);}void st64(unsigned p,std::uint64_t v){store(p,v);}
void set32(Reg128&r,unsigned v){r.sd[0]=static_cast<std::int32_t>(v);}
bool preempt(Cpu&){throw std::runtime_error("unexpected preemption");}
void breakpoint(Cpu&,unsigned){throw std::runtime_error("unexpected arithmetic breakpoint");}
void unit_00A6(Cpu&,unsigned,unsigned);void unit_00AB(Cpu&,unsigned,unsigned);void call(Cpu&,unsigned,unsigned);
}
#include "native_music_game_loop_aot.inc"
namespace proof {
void unit_00A6(Cpu&c,unsigned entry,unsigned){if(entry==92){original_release::run(c,0x3990c8);return;}assert(entry==109||entry==104);original_account::run(c,entry==109?0x3993f8:0x399338);}
void unit_00AB(Cpu&c,unsigned entry,unsigned){assert(entry==10||entry==11);original_job::run(c,entry==10?0x3ac150:0x3ac168);}
void loop_call(Cpu&,unsigned,unsigned);
void call(Cpu&c,unsigned target,unsigned depth){if(target==0x398558){original_notify::run(c,0x398558);return;}loop_call(c,target,depth);}
std::int16_t sample(unsigned frame,bool right){return static_cast<std::int16_t>(right?32767-((frame*7919u)%65536u):((frame*7919u)%65536u)-32768);}
}

namespace proof {
constexpr unsigned Q=0x10000,V=0x11000;
unsigned snapshots=0,restores=0,queuePosition=0,resets=0,acquired=0,consumed=0;
std::vector<unsigned> calls;
bool replacing=false,skip_post=false;
std::uint8_t ld8(unsigned p){return load<std::uint8_t>(p);}
void st8(unsigned p,std::uint8_t v){store(p,v);}
void observe_loop(Cpu&c,unsigned pc){if(replacing&&!(skip_post&&pc==0x3a1d44))replacement_observe(c,pc);}
void unit_00A8(Cpu&c,unsigned entry,unsigned){
 assert(c.r[4].w[0]==T);calls.push_back(entry);
 switch(entry){
 case 283:set32(c.r[2],ld32(D+40));break;case 284:set32(c.r[2],ld32(D+44));break;case 285:set32(c.r[2],ld32(D+48));break;
 case 274:st32(T+64,c.r[5].w[0]);break;case 273:st32(T+60,c.r[5].w[0]);break;case 275:st32(T+68,c.r[5].w[0]);break;case 264:st32(T+52,c.r[5].w[0]);break;
 case 272:st32(T+72,c.r[5].w[0]);st32(T+76,c.r[6].w[0]);break;
 case 298:++snapshots;for(unsigned i=0;i<4;++i)st16(D+172+i*2,ld16(J+std::array<unsigned,4>{40,44,42,46}[i]));for(unsigned i=0;i<3;++i)st16(D+166+i*2,ld16(J+52+i*2));break;
 case 299:++restores;for(unsigned i=0;i<4;++i)st16(J+std::array<unsigned,4>{40,44,42,46}[i],ld16(D+172+i*2));for(unsigned i=0;i<3;++i)st16(J+52+i*2,ld16(D+166+i*2));break;
 default:throw std::runtime_error("unknown wrapper");}
 c.pc=c.r[31].w[0];
}

// Source queue vtable contracts: acquire(mode1,n,descriptor), retire(mode0,
// descriptor), reset(). No actual I/O, decode or arbitrary callback success.
void loop_call(Cpu&c,unsigned target,unsigned){
 assert(c.r[4].w[0]==Q);
 if(target==0x100){assert(c.r[5].w[0]==1);acquired=c.r[6].w[0];st32(c.r[7].w[0],0x7000);st32(c.r[7].w[0]+4,acquired);}
 else if(target==0x104){assert(c.r[5].w[0]==0);assert(ld32(c.r[6].w[0])==0x7000);assert(ld32(c.r[6].w[0]+4)==acquired);queuePosition+=acquired;consumed+=acquired;}
 else if(target==0x108){queuePosition=0;++resets;}
 else throw std::runtime_error("unknown queue callback");
 c.pc=c.r[31].w[0];
}
}
int main(int argc,char**argv){using namespace proof;using proof::ld32;using proof::st16;using proof::st32;using proof::st64;
 assert(argc==6||argc==7);const bool manifest_policy_only=argc==7&&std::string_view(argv[6])=="--manifest-policy";
 const unsigned fault=argc==7&&!manifest_policy_only?std::stoul(argv[6]):0;manifest=argv[1];const unsigned start=std::stoul(argv[2]),length=std::stoul(argv[3]),mode=std::stoul(argv[4]),version=std::stoul(argv[5]);
 const unsigned total=start+length,header=64;
 std::vector<std::uint8_t> reference(kRamSize);Cpu reference_cpu{};
 for(unsigned pass=0;pass<2;++pass){
  Context context;setup(context,header,version,false,total); // finite header must reject loop pack
  ps2::iop::native_music::configure_game_lossless(retail_sha256,manifest,fault!=8&&!manifest_policy_only);
  st16(D+36,1);w(D+40,start);w(D+44,header+start/32*36);w(D+48,total);w(D+52,header+total/32*36);
  const auto off=version==3?22u:34u;g_ram[HEAD+off+1]=1;
  be(HEAD+off+6,start);be(HEAD+off+10,header+start/32*36);be(HEAD+off+14,total);be(HEAD+off+18,header+total/32*36);
  // Replay a witnessed fresh start, not a forced binding.
  Cpu c{};c.r[4].w[0]=H;c.r[6].w[0]=17;replacement_observe(c,0x3aa378);
  c.r[16].w[0]=H;c.r[17].w[0]=0;c.r[18].w[0]=17;replacement_observe(c,0x3aa4a8);
  c.r[16].w[0]=T;replacement_observe(c,0x3a13d4);
  c.r[16].w[0]=0x7000;c.r[19].w[0]=T;c.r[18].w[0]=D;c.r[17].w[0]=header;c.r[29].w[0]=SP;
  if(fault==6)be(HEAD+off+6,start+32); // original bytes disagree with parsed fields
  replacement_observe(c,0x3a1608);
  if(fault==6||fault==7||fault==8){assert(!replacement_stats().headers);return 0;}
  assert(replacement_stats().headers==1);
  replacing=pass!=0;skip_post=fault==5;
  w(T+60,start);w(T+68,header);w(T+48,header);w(T+72,0x3aa980);w(T+76,H);
  w(H+20,Q);w(Q,V);w(V+24,0x100);w(V+32,0x104);w(V+20,0x108);g_ram[H+2]=mode;g_ram[H+108]=1;w(H+80,64);
  w(D+64,2048);w(D+68,4096);snapshots=restores=resets=consumed=acquired=queuePosition=0;calls.clear();
  unsigned published=0;
  for(unsigned segment=0;segment<5;++segment){
   const auto begin=segment?start:0,limit=segment?length:start;
   for(unsigned offset=0;offset<limit;){
    const auto frames=std::min(limit-offset,256u),position=published%2048;
    w(D+104,position);w(D+112,limit-offset);w(J+12,3);w(J+16,frames/16);w(J+28,frames/16);
    w(J+32,L+position*2);w(J+36,R+position*2);
    for(unsigned i=0;i<frames;++i){st16(L+(position+i)*2,777);st16(R+(position+i)*2,888);}
    c={};c.r[16].w[0]=D;c.r[29].w[0]=SP;c.budget=1000000;st64(SP+32,0x12345678);
    // Corrupt only the compressed intro cursor; frame counts remain plausible.
    // Both baseline and replacing passes run the same original state afterward.
    if((fault==9&&segment==0&&offset==0)||(fault==10&&segment==0&&offset==256))w(T+68,ld32(T+68)+1);
    if(replacing&&fault&&fault!=9&&fault!=10&&((segment==1&&offset==0)||(fault==5&&offset>0))) {
     if(fault==1)w(D+40,start+32);
     if(fault==2)w(T+52,start+32);
     if(fault==3)invalidate_replacement_bindings();
     if(fault==4){Cpu stop{};stop.r[4].w[0]=H;replacement_observe(stop,0x3a7968);}
     const auto old=replacement_stats().frames;std::vector<std::uint8_t> unchanged(g_ram,g_ram+kRamSize);
     observe_loop(c,0x399688);
     assert(replacement_stats().frames==old);assert(!std::memcmp(unchanged.data(),g_ram,kRamSize));
     return 0;
    }
    observe_loop(c,0x399688);
    const bool admitted=replacing&&fault!=9&&!(fault==10&&(segment||offset>=256));
    if(replacing&&!admitted){
     assert(replacement_stats().frames==(fault==10?256u:0u));
     for(unsigned i=0;i<frames;++i){assert(load<std::int16_t>(L+(position+i)*2)==777);assert(load<std::int16_t>(R+(position+i)*2)==888);}
    }
    if(admitted){assert(replacement_stats().frames==published+frames);for(unsigned i=0;i<frames;++i){assert(load<std::int16_t>(L+(position+i)*2)==sample(begin+offset+i,false));assert(load<std::int16_t>(R+(position+i)*2)==sample(begin+offset+i,true));}}
    original_done::run(c,0x399688);
    // Exact original publication tail after both queue channels accepted PCM.
    c={};c.r[18].w[0]=T;c.r[19].w[0]=frames;c.r[23].w[0]=D;c.r[22].w[0]=2;c.r[2].w[0]=2;c.r[29].w[0]=SP;c.budget=1000000;st32(SP+32,frames/32*36);st64(SP+120,0x12345678);
    original_publish::run(c,0x3a1ce0);assert(c.pc==0x12345678);
    published+=frames;offset+=frames;
   }
   c={};c.r[4].w[0]=H;c.r[29].w[0]=0x18000;c.r[31].w[0]=0xdead;c.budget=1000000;
   if(segment==0)original_intro::run(c);else original_repeat::run(c);
   assert(c.pc==0xdead&&ld32(T+52)==start&&ld32(T+64)==0);
  }
  assert(snapshots==1&&restores==4);
  if(!pass){std::memcpy(reference.data(),g_ram,kRamSize);reference_cpu=c;}
  else {assert(replacement_stats().frames==(fault==9?0u:fault==10?256u:start+length*4));assert(!std::memcmp(&c,&reference_cpu,sizeof c));assert(!std::memcmp(g_ram,reference.data(),L));assert(!std::memcmp(g_ram+R+8192,reference.data()+R+8192,kRamSize-R-8192));}
 }
 std::cout<<"original completion + publication + intro/repeat loop PCM equivalence PASS\n";
}
