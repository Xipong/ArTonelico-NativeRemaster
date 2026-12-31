
#include <cassert>
#include <cstring>
#include <fstream>
#include <iostream>
#include <vector>
#include <stdexcept>
#include "presentation.hpp"
#include "ps2/cpu.hpp"
#include "ps2/mmi.hpp"
#include "ps2/fpu.hpp"
namespace ps2 {
std::vector<unsigned char> ram(32*1024*1024);
void set32(Reg128&r,std::uint32_t x){r.sd[0]=static_cast<std::int32_t>(x);}
void fpu_compare(Cpu&c,bool t){c.fcr31=t?(c.fcr31|kFpuCondition):(c.fcr31&~kFpuCondition);}
bool preempt(Cpu&){throw std::runtime_error("unexpected preemption");}
template<class T>T load(unsigned a){assert(a<=ram.size()&&sizeof(T)<=ram.size()-a);T v;std::memcpy(&v,&ram[a],sizeof v);return v;}
template<class T>void store(unsigned a,T v){assert(a<=ram.size()&&sizeof(T)<=ram.size()-a);std::memcpy(&ram[a],&v,sizeof v);}
auto ld8(unsigned a){return load<std::uint8_t>(a);}auto ld16(unsigned a){return load<std::uint16_t>(a);}auto ld32(unsigned a){return load<std::uint32_t>(a);}auto ld64(unsigned a){return load<std::uint64_t>(a);}
void st8(unsigned a,std::uint8_t v){store(a,v);}void st16(unsigned a,std::uint16_t v){store(a,v);}void st32(unsigned a,std::uint32_t v){store(a,v);}void st64(unsigned a,std::uint64_t v){store(a,v);}
#include "fixtures/scalar_gprs64.inc"
}
namespace gen {using namespace ps2;constexpr unsigned kMaxDepth=192;unsigned data_size,heap=0x500000;
void unit_0009(Cpu&,unsigned,unsigned);void unit_000A(Cpu&,unsigned,unsigned);
void unit_0000(Cpu&c,unsigned e,unsigned){
 if(e==299){set32(c.r[2],0x200000);st32(c.r[5].w[0],data_size);}
 else if(e==69){assert(c.r[5].w[0]<=1<<20);set32(c.r[2],heap);heap+=(c.r[5].w[0]+15)&~15;}
 else if(e!=73)throw std::runtime_error("unexpected loader boundary");
 c.pc=c.r[31].w[0];
}
void unit_00B5(Cpu&c,unsigned e,unsigned){assert(e==154);assert(c.r[4].w[0]+c.r[6].w[0]<=ram.size());assert(c.r[5].w[0]+c.r[6].w[0]<=ram.size());std::memcpy(&ram[c.r[4].w[0]],&ram[c.r[5].w[0]],c.r[6].w[0]);c.pc=c.r[31].w[0];}
}
#include "animation_consumers.hpp"

int main(int argc,char**argv){using namespace ps2;assert(argc==2);std::ifstream f(argv[1],std::ios::binary);std::vector<unsigned char> h{std::istreambuf_iterator<char>(f),{}};assert(h.size()>12&&h.size()<1<<20);gen::data_size=h.size();std::memcpy(&ram[0x200000],h.data(),h.size());
 Cpu c{};set32(c.r[29],0x1f00000);set32(c.r[31],0xdeadbeef);set32(c.r[4],0x10000);set32(c.r[5],0x11000);set32(c.r[6],0);set32(c.r[7],0x12000);c.budget=10000000;gen::unit_000A(c,225,0);assert(c.pc==0xdeadbeef);
 const unsigned count=ld8(0x10000);assert(count==h[3]&&count>0);assert(ld32(0x10004)==ld32(0x12000)+12);
 const unsigned object=0x13000;st32(object+8,0x10000);st32(object+48,0x3f800000);set32(c.r[4],object);set32(c.r[5],0);set32(c.r[31],0xdeadbeef);gen::unit_0009(c,141,0);
 std::vector<unsigned> durations;unsigned total=0;for(unsigned i=0;i<count;++i){unsigned d=unsigned(h[14+i*10])|(unsigned(h[15+i*10])<<8);assert(d>0);durations.push_back(d);total+=d;}
 for(unsigned tick=1;tick<=total+32;++tick){set32(c.r[4],object);set32(c.r[31],0xdeadbeef);c.budget=1000000;gen::unit_0009(c,129,0);assert(c.pc==0xdeadbeef&&c.r[29].w[0]==0x1f00000);
 unsigned index=0,rem=tick;while(index+1<count&&rem>=durations[index])rem-=durations[index++];if(index+1==count&&rem>=durations[index])rem=durations[index]-1;
 assert(ld16(object+126)==index&&ld16(object+128)==rem);
 }
 auto frame=ld16(object+126),timer=ld16(object+128);st64(object+144,ld64(object+144)|(1ull<<35));for(int i=0;i<20;++i){set32(c.r[4],object);set32(c.r[31],0xdeadbeef);gen::unit_0009(c,129,0);}assert(ld16(object+126)==frame&&ld16(object+128)==timer);

 // Controlled event driver, not a real GPU or wall-clock gameplay test.
 // Runtime NTSC VBlank uses 60 Hz. Never call the actor from present events.
 for(int refresh : {30,60,75,120,144,165,240}) {
   host_presentation::Boundary boundary;boundary.configure(refresh);
   st64(object+144,0);set32(c.r[4],object);set32(c.r[5],0);set32(c.r[31],0xdeadbeef);gen::unit_0009(c,141,0);
   unsigned ticks=0;std::uint64_t next_source=1000000000ull/60, next_present=0;
   const auto stop=(std::uint64_t(total)+32)*1000000000ull/60;
   while(next_source<=stop || next_present<=stop) {
     if(next_source<=next_present && next_source<=stop) {
       ++ticks;set32(c.r[4],object);set32(c.r[31],0xdeadbeef);c.budget=1000000;gen::unit_0009(c,129,0);boundary.ee_vblank();
       unsigned index=0,rem=ticks;while(index+1<count&&rem>=durations[index])rem-=durations[index++];if(index+1==count&&rem>=durations[index])rem=durations[index]-1;
       assert(ld16(object+126)==index&&ld16(object+128)==rem);
       next_source=std::uint64_t(ticks+1)*1000000000ull/60;
     } else if(next_present<=stop) {
       const auto before_frame=ld16(object+126),before_timer=ld16(object+128);
       const auto now=host_presentation::Clock::time_point(std::chrono::nanoseconds(next_present));
       if(boundary.begin(now))boundary.completed(true,now);
       assert(ld16(object+126)==before_frame&&ld16(object+128)==before_timer);
       next_present+=std::uint64_t(std::ceil(1e9/refresh));
     } else break;
   }
   assert(ticks==total+32);assert(boundary.snapshot().ee==ticks);
   assert(ld16(object+126)==count-1&&ld16(object+128)==durations.back()-1);
 }
 std::cout<<"PASS actual HSE load/reset/forward timing: "<<count<<" frames, "<<total<<" source ticks; GPU/scheduler not exercised\n";
}
