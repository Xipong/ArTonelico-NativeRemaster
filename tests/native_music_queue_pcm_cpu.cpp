#include <cassert>
#include <cstring>
#include <iostream>
#include <vector>
#include <stdexcept>
#include "ps2/cpu.hpp"
#include "bozo/native/compiled_libraries.h"
#include "cri_adxi_descriptor.hpp"
#include <fstream>
#include <iterator>
#include "ps2/mmi.hpp"
namespace ps2 {
std::vector<unsigned char> ram(32*1024*1024);
void set32(Reg128&r,std::uint32_t x){r.sd[0]=static_cast<std::int32_t>(x);}
bool preempt(Cpu&){throw std::runtime_error("unexpected preemption");}
template<class T>T load(unsigned a){assert(a<=ram.size()&&sizeof(T)<=ram.size()-a);T v;std::memcpy(&v,&ram[a],sizeof v);return v;}
template<class T>void store(unsigned a,T v){assert(a<=ram.size()&&sizeof(T)<=ram.size()-a);std::memcpy(&ram[a],&v,sizeof v);}
auto ld8(unsigned a){return load<std::uint8_t>(a);}auto ld16(unsigned a){return load<std::uint16_t>(a);}
auto ld32(unsigned a){return load<std::uint32_t>(a);}auto ld64(unsigned a){return load<std::uint64_t>(a);}
void st8(unsigned a,std::uint8_t v){store(a,v);}
void st16(unsigned a,std::uint16_t v){store(a,v);}
void st32(unsigned a,std::uint32_t v){store(a,v);}void st64(unsigned a,std::uint64_t v){store(a,v);}
}


namespace gen {using namespace ps2;constexpr unsigned kMaxDepth=192,kUnwind=1;
constexpr unsigned T=0x10000,Buf=0x20000,Ack=Buf+2112,Record=0x8f2750;
unsigned Handle,Destination,Requested=1;std::vector<std::int16_t> captured;bool drop_dma=false;bozo::native::irx::CompiledLibraries *host;
unsigned serialized,responses,dmas,caches;bool retry;
void packet(Cpu&,unsigned);
void call(Cpu&c,unsigned t,unsigned depth){unsigned ret=c.r[31].w[0];if(t==0x3b7ab0){assert(c.r[4].w[0]==0&&c.r[5].w[0]==Buf&&c.r[6].w[0]==2112);++serialized;packet(c,depth);}else {assert(t==0x123400&&c.r[4].w[0]==0x55&&c.r[5].w[0]==Buf&&c.r[6].w[0]==2112);++responses;c.pc=ret;}}
void unit_0090(Cpu&c,unsigned e,unsigned){if(e==384||e==390){++caches;}else {assert(e==328&&c.r[4].w[0]==T+48&&c.r[5].w[0]==1);assert(ld32(T+48)==Buf&&ld32(T+52)==Destination&&ld32(T+56)==2176&&ld32(T+60)==0);unsigned count=ld32(Buf);assert(count==1||count==3);unsigned last=Buf+16*count;assert(ld16(last)==2&&ld32(last+4)==Handle&&ld32(last+8)==Requested);if(count==3){assert(ld16(Buf+16)==9&&ld32(Buf+20)==Handle&&ld32(Buf+24)==0&&ld32(Buf+28)==unsigned(-15));assert(ld16(Buf+32)==9&&ld32(Buf+36)==Handle&&ld32(Buf+40)==1&&ld32(Buf+44)==15);}++dmas;auto bytes=host->allocatedBuffer(Destination,2176);if(!drop_dma)std::memcpy(bytes.data(),ram.data()+Buf,2176);set32(c.r[2],73);}c.pc=c.r[31].w[0];}
void packet(Cpu&c,unsigned depth){goto L_003B7AB0;
#include "packet.inc"
}
void registration(Cpu&c,unsigned depth){goto L_003B2F30;
#include "registration.inc"
}
void pump(Cpu&c,unsigned depth){goto L_003B2F40;
#include "pump.inc"
}
Cpu cpu(){Cpu c{};set32(c.r[29],0x1f00000);set32(c.r[31],0xdeadbeef);c.budget=100000;return c;}
void invoke(){auto c=cpu();set32(c.r[4],T);pump(c,0);assert(c.pc==0xdeadbeef&&c.r[29].w[0]==0x1f00000);}
void setup(){serialized=responses=dmas=caches=0;st8(T,1);st8(T+2,1);st32(T+12,Buf);st32(T+16,2112);st32(T+20,Ack);st32(T+24,Destination);st32(T+28,2176);st32(T+32,0x123400);st32(T+36,0x55);st32(0x8e84ac,1);st8(Record,1);st32(Record+32,Handle);st8(Record+80,1);st8(Record+82,2);st8(Record+83,2);st32(Record+64,unsigned(-15));st32(Record+68,15);auto c=cpu();set32(c.r[4],T);set32(c.r[5],0x3b7ab0);set32(c.r[6],0);registration(c,0);assert(ld32(T+40)==0x3b7ab0&&ld32(T+44)==0);}
}

int main(int argc,char**argv){using namespace ps2;using namespace gen;assert(argc==2||(argc==3&&std::string_view(argv[2])=="--drop-dma"));drop_dma=argc==3;
 std::ifstream f(argv[1],std::ios::binary);std::vector<std::uint8_t> image{std::istreambuf_iterator<char>(f),{}};assert(image.size()==0x16200);
 bozo::libs::Libraries services(ram.data(),ram.size());services.printOutput=false;bozo::native::irx::CompiledLibraries native(services,0x120000);host=&native;std::uint64_t clock=123456;services.setEeCycle(clock);native.advanceTo(clock);native.addImage(descriptor(image));assert(native.startImage("cri_adxi.irx;1")>=0);
 auto rpc=[&](unsigned method,std::initializer_list<unsigned> words,unsigned replies=0){std::array<std::uint8_t,16> bytes{};unsigned off=0;for(auto w:words){std::memcpy(bytes.data()+off,&w,4);off+=4;}bozo::libs::Guest guest(bytes.data(),bytes.size());services.sif.servers.at(0x90000200)(services,guest,{method,0,off,0,replies*4});unsigned result=0;std::memcpy(&result,bytes.data(),4);return result;};
 rpc(0x40c,{48000},1);const auto pool=native.allocateBuffer(2048);assert(pool);rpc(0x40a,{2,pool,2048});unsigned queues[2];unsigned channel=0;for(auto&i:queues){auto buffer=native.allocateBuffer(4096);assert(buffer);i=rpc(0x420,{buffer,4096,0},1);assert(i);auto acquired=rpc(0x426,{i,0,4096},2);assert(acquired==buffer);auto memory=native.allocatedBuffer(buffer,4096);for(unsigned k=0;k<2048;++k){std::int16_t value=channel?-(14000+int(k)):10000+int(k);std::memcpy(memory.data()+2*k,&value,2);}rpc(0x428,{i,1,buffer,4096});++channel;}
 Handle=rpc(0x408,{2,0,queues[0],queues[1]},1);assert(Handle>=0x10e770&&Handle<0x10e770+16*28);
 Destination=native.allocateBuffer(2176);assert(Destination);assert(rpc(2,{1,Buf,Destination,2176},1)==0x10e2d4);setup();invoke();assert(serialized==1&&dmas==1&&ld8(T+1)==1&&ld32(T+8)==1&&ld32(Ack+60)==1);
 invoke();assert(serialized==1&&dmas==1);unsigned ticks=0;while(ld32(Ack+60)!=2&&ticks++<128){clock+=6144u*128u;services.setEeCycle(clock);auto*m=native.advanceTo(clock);std::int16_t samples[4096];auto n=m->take(samples,2048);captured.insert(captured.end(),samples,samples+2*n);}assert(ld32(Ack+60)==2);assert(ticks<128);st8(T+2,0);invoke();assert(responses==1&&serialized==1&&ld8(T+1)==0&&ld32(T+8)==2);
 for(unsigned step=0;step<64;++step){clock+=6144u*128u;services.setEeCycle(clock);auto*m=native.advanceTo(clock);std::int16_t samples[4096];auto n=m->take(samples,2048);captured.insert(captured.end(),samples,samples+2*n);}
 Requested=0;st8(Record+80,0);st8(T+2,1);invoke();assert(serialized==2&&dmas==2&&ld32(T+8)==3);invoke();assert(serialized==2&&dmas==2);unsigned stop_ticks=0;while(ld32(Ack+60)!=4&&stop_ticks++<128){clock+=6144u*128u;services.setEeCycle(clock);auto*m=native.advanceTo(clock);std::int16_t samples[4096];auto n=m->take(samples,2048);captured.insert(captured.end(),samples,samples+2*n);}assert(ld32(Ack+60)==4&&stop_ticks<128);st8(T+2,0);invoke();assert(responses==2&&ld8(T+1)==0&&ld32(T+8)==4);

 const auto gain=[](int value){auto mul=[](int v,int g){const long long x=1ll*v*g;return int(x>=0?x/32768:-((-x+32767)/32768));};return mul(mul(mul(value,32767),32766),32766);};
 unsigned frames=0;bool ended=false;for(unsigned f=0;f<captured.size()/2;++f){int l=captured[2*f],r=captured[2*f+1];if(!l&&!r){if(frames)ended=true;continue;}assert(!ended);assert(frames<2048);assert(l==gain(10000+int(frames)));assert(r==gain(-(14000+int(frames))));++frames;}
 assert(frames==2048);std::cout<<"2048 exact asymmetric stereo frames through original EE pan/run packets, actual IRX queues/ACK and native mixer; no global handoff\n";
}
