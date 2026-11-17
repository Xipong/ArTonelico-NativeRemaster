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
#include "native_music_game_aot.inc"
namespace proof {
void unit_00A6(Cpu&c,unsigned entry,unsigned){assert(entry==109||entry==104);original_account::run(c,entry==109?0x3993f8:0x399338);}
void unit_00AB(Cpu&c,unsigned entry,unsigned){assert(entry==10||entry==11);original_job::run(c,entry==10?0x3ac150:0x3ac168);}
void call(Cpu&c,unsigned target,unsigned){assert(target==0x398558);original_notify::run(c,0x398558);}
std::int16_t sample(unsigned frame,bool right){return static_cast<std::int16_t>(right?32767-((frame*7919u)%65536u):((frame*7919u)%65536u)-32768);}
}
int main(int argc,char**argv){
 assert(argc==3||argc==4);const unsigned headerBytes=argc==4?std::stoul(argv[3]):64;manifest=argv[1];Context context;const unsigned total=std::stoul(argv[2]);
 auto c=setup(context,headerBytes,4,true,total);
 // Refuse a job larger than the final padded ADX block or one whose full
 // decoded buffers do not fit, even though the valid tail alone would fit.
 if(total<32) {
  w(J+16,4);w(J+28,4);std::vector<std::uint8_t> unchanged(g_ram,g_ram+kRamSize);
  replacement_observe(c,0x399688);assert(!replacement_stats().frames);assert(!std::memcmp(g_ram,unchanged.data(),kRamSize));
  c=setup(context,headerBytes,4,true,total);w(D+96,total);
  unchanged.assign(g_ram,g_ram+kRamSize);replacement_observe(c,0x399688);
  assert(!replacement_stats().frames);assert(!std::memcmp(g_ram,unchanged.data(),kRamSize));
  c=setup(context,headerBytes,4,true,total);
 }

 // Original ring has overflow space; independent channels are never mixed.
 w(D+64,2048);w(D+68,4096);
 unsigned cursor=0,blocks=0,wraps=0;
 std::vector<std::uint8_t> before(kRamSize),reference(kRamSize);
 while(cursor<total){
  const unsigned frames=std::min(total-cursor,std::array<unsigned,4>{32,256,512,128}[blocks%4]);
  const unsigned decoded=(frames+31)/32*32;
  const unsigned position=cursor%2048;
  w(D+104,position);w(D+112,total-cursor);w(T+64,cursor);w(J+12,3);w(J+16,decoded/16);w(J+28,decoded/16);
  w(J+32,L+position*2);w(J+36,R+position*2);
  for(unsigned i=0;i<decoded;++i){proof::st16(L+(position+i)*2,777);proof::st16(R+(position+i)*2,888);}
  c={};c.r[16].w[0]=D;c.r[29].w[0]=SP;c.budget=1000000;proof::st64(SP+32,0x12345678);
  const auto entry=c;std::memcpy(before.data(),g_ram,kRamSize);
  original_done::run(c,0x399688);assert(c.pc==0x12345678);std::memcpy(reference.data(),g_ram,kRamSize);const auto reference_cpu=c;
  std::memcpy(g_ram,before.data(),kRamSize);c=entry;
  replacement_observe(c,0x399688);
  assert(replacement_stats().frames==cursor+frames);
  for(unsigned i=0;i<frames;++i){assert(proof::load<std::int16_t>(L+(position+i)*2)==proof::sample(cursor+i,false));assert(proof::load<std::int16_t>(R+(position+i)*2)==proof::sample(cursor+i,true));}
  for(unsigned i=frames;i<decoded;++i){assert(proof::load<std::int16_t>(L+(position+i)*2)==777);assert(proof::load<std::int16_t>(R+(position+i)*2)==888);}
  original_done::run(c,0x399688);assert(c.pc==0x12345678);
  assert(!std::memcmp(&c,&reference_cpu,sizeof c));
  // Every byte outside the two PCM buffers must match unmodified execution:
  // source counters, job/history, callback, stack, transport and control bytes.
  assert(!std::memcmp(g_ram,reference.data(),L));
  assert(!std::memcmp(g_ram+R+8192,reference.data()+R+8192,kRamSize-R-8192));
  assert(proof::ld32(D+136)==999+cursor+frames&&proof::ld32(D+140)==cursor+frames);
  assert(proof::ld32(D+144)==frames&&proof::ld32(D+148)==decoded/32*36&&proof::ld32(J+12)==0);
  if(position+frames>=2048){++wraps;for(unsigned i=0;i<position+frames-2048;++i){assert(proof::load<std::int16_t>(L+i*2)==proof::sample(cursor+2048-position+i,false));assert(proof::load<std::int16_t>(R+i*2)==proof::sample(cursor+2048-position+i,true));}}
  cursor+=frames;++blocks;
 }
 assert(wraps==total/2048);assert(replacement_stats().frames==total);
 // The same completion cannot publish the tail a second time.
 w(D+112,0);const auto final_frames=replacement_stats().frames;
 replacement_observe(c,0x399688);assert(replacement_stats().frames==final_frames);
 std::cout<<"whole-track source binding and original AOT ring/completion equivalence PASS blocks="<<blocks<<" wraps="<<wraps<<'\n';
}
