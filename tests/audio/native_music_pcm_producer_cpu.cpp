#include <functional>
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
void breakpoint(Cpu&,unsigned){throw std::runtime_error("unexpected breakpoint");}
std::uint64_t mask(unsigned n){return n==64?~0ull:(1ull<<n)-1;}
void ldl(Reg128&r,unsigned a){unsigned n=(7-(a&7))*8;r.d[0]=(ld64(a&~7u)<<n)|(r.d[0]&mask(n));}
void ldr(Reg128&r,unsigned a){unsigned n=(a&7)*8;r.d[0]=(ld64(a&~7u)>>n)|(r.d[0]&~mask(64-n));}
void sdl(Reg128&r,unsigned a){unsigned n=(7-(a&7))*8;st64(a&~7u,(r.d[0]>>n)|(ld64(a&~7u)&~mask(64-n)));}
void sdr(Reg128&r,unsigned a){unsigned n=(a&7)*8;st64(a&~7u,(r.d[0]<<n)|(ld64(a&~7u)&mask(n)));}

}


namespace gen {using namespace ps2;constexpr unsigned kMaxDepth=192,kUnwind=1;
constexpr unsigned T=0x10000,Buf=0x20000,Ack=Buf+2112,Record=0x8f2750;
unsigned Handle,Destination,Requested=1;std::vector<std::int16_t> captured;bool drop_dma=false;bozo::native::irx::CompiledLibraries *host;
unsigned serialized,responses,dmas,caches;bool retry;
void packet(Cpu&,unsigned);
constexpr unsigned P=0x8fa790,Src=0x61000,Dst=0x62000,Vt=0x63000,Data=0x70000;
std::function<std::array<unsigned,4>(unsigned,std::initializer_list<unsigned>,unsigned)> rpc_words;
unsigned source_left=4096,source_retired=0,queue_id=0,producer_dma=0,commits=0;bool reject_dma=false,dma_busy=false;
void producer(Cpu&,unsigned);
void queue_call(Cpu& c,unsigned t){
 unsigned object=c.r[4].w[0],mode=c.r[5].w[0];bool source=object==Src;assert(source||object==Dst);
 if(t==0x111100){assert(mode==(source?1u:0u));unsigned d=c.r[7].w[0];if(source){st32(d,source_left?Data:0);st32(d+4,source_left);}else{auto v=rpc_words(0x426,{queue_id,0,4096},2);st32(d,v[0]);st32(d+4,v[1]);}}
 else {unsigned d=c.r[6].w[0],a=ld32(d),n=ld32(d+4);if(t==0x111104){assert(mode==(source?1u:0u));if(!source&&n)rpc_words(0x427,{queue_id,0,a,n},0);}
 else {assert(t==0x111108&&mode==(source?0u:1u));if(source){assert(a==Data&&n==4096&&source_left==4096);source_retired+=n;source_left=0;}else {assert(n==4096);rpc_words(0x428,{queue_id,1,a,n},0);++commits;}}}
 c.pc=c.r[31].w[0];
}
void unit_00A8(Cpu&,unsigned,unsigned){throw std::runtime_error("unexpected producer diagnostic");}
void unit_00AE(Cpu&c,unsigned e,unsigned depth){assert(e==338);goto L_003BBAC0;
#include "split.inc"
}

void call(Cpu&c,unsigned t,unsigned depth){unsigned ret=c.r[31].w[0];if(t>=0x111100&&t<=0x111108){queue_call(c,t);return;}if(t==0x3b7ab0){assert(c.r[4].w[0]==0&&c.r[5].w[0]==Buf&&c.r[6].w[0]==2112);++serialized;packet(c,depth);}else {assert(t==0x123400&&c.r[4].w[0]==0x55&&c.r[5].w[0]==Buf&&c.r[6].w[0]==2112);++responses;c.pc=ret;}}
void unit_0090(Cpu&c,unsigned e,unsigned){if(e==326){assert(c.r[4].w[0]==91);set32(c.r[2],dma_busy?0:unsigned(-1));}else if(e==384||e==390){++caches;}else if(e==328&&c.r[4].w[0]==P+28){assert(c.r[5].w[0]==1&&ld32(P+28)==Data&&ld32(P+36)==4096&&ld32(P+40)==0);++producer_dma;if(!reject_dma){auto view=host->allocatedBuffer(ld32(P+32),4096);std::memcpy(view.data(),ram.data()+Data,4096);}set32(c.r[2],reject_dma?0:91);}else {assert(e==328&&c.r[4].w[0]==T+48&&c.r[5].w[0]==1);assert(ld32(T+48)==Buf&&ld32(T+52)==Destination&&ld32(T+56)==2176&&ld32(T+60)==0);unsigned count=ld32(Buf);assert(count==1||count==3);unsigned last=Buf+16*count;assert(ld16(last)==2&&ld32(last+4)==Handle&&ld32(last+8)==Requested);if(count==3){assert(ld16(Buf+16)==9&&ld32(Buf+20)==Handle&&ld32(Buf+24)==0&&ld32(Buf+28)==unsigned(-15));assert(ld16(Buf+32)==9&&ld32(Buf+36)==Handle&&ld32(Buf+40)==1&&ld32(Buf+44)==15);}++dmas;auto bytes=host->allocatedBuffer(Destination,2176);if(!drop_dma)std::memcpy(bytes.data(),ram.data()+Buf,2176);set32(c.r[2],73);}c.pc=c.r[31].w[0];}
void packet(Cpu&c,unsigned depth){goto L_003B7AB0;
#include "packet.inc"
}
void producer(Cpu&c,unsigned depth){goto L_003C0D10;
#include "producer.inc"
}
void unit_00B0(Cpu&c,unsigned e,unsigned depth){assert(e==92);producer(c,depth);}
void unit_00AC(Cpu&c,unsigned e,unsigned){assert(e==402);c.pc=c.r[31].w[0];}
void worker(Cpu&c,unsigned depth){goto L_003C1080;
#include "worker.inc"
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
 rpc_words=[&](unsigned method,std::initializer_list<unsigned> words,unsigned replies){std::array<unsigned,4> bytes{};unsigned off=0;for(auto w:words)bytes[off++]=w;bozo::libs::Guest guest(reinterpret_cast<std::uint8_t*>(bytes.data()),16);services.sif.servers.at(0x90000200)(services,guest,{method,0,off*4,0,replies*4});return bytes;};
 auto rpc=[&](unsigned m,std::initializer_list<unsigned>w,unsigned n=0){return rpc_words(m,w,n)[0];};
 rpc(0x40c,{48000},1);const auto pool=native.allocateBuffer(2048);assert(pool);rpc(0x40a,{2,pool,2048});unsigned queues[2];unsigned channel=0;for(auto&i:queues){auto buffer=native.allocateBuffer(4096);assert(buffer);i=rpc(0x420,{buffer,4096,0},1);assert(i);queue_id=i;source_left=4096;source_retired=commits=producer_dma=0;
 for(unsigned k=0;k<2048;++k)st16(Data+2*k,channel?-(14000+int(k)):10000+int(k));
 st32(Src,Vt);st32(Dst,Vt);st32(Vt+24,0x111100);st32(Vt+28,0x111104);st32(Vt+32,0x111108);st8(P,1);st8(P+1,1);st8(P+2,0);st32(P+4,Src);st32(P+8,Dst);st32(P+56,64);
 auto produce=[&]{auto c=cpu();set32(c.r[4],P);worker(c,0);assert(c.pc==0xdeadbeef&&c.r[29].w[0]==0x1f00000);};
 reject_dma=true;produce();assert(producer_dma==1&&ld8(P+2)==0&&commits==0&&source_retired==0);
 reject_dma=false;produce();assert(producer_dma==2&&ld8(P+2)==1&&commits==0&&source_retired==0);
 assert(rpc(0x429,{queue_id,1},1)==0); // copied bytes are not yet published
 dma_busy=true;produce();assert(ld8(P+2)==1&&commits==0&&source_retired==0&&producer_dma==2);dma_busy=false;
 produce();assert(ld8(P+2)==0&&commits==1&&source_retired==4096);assert(rpc(0x429,{queue_id,1},1)==4096);
 source_left=4096;produce();assert(ld8(P+2)==0&&commits==1&&source_retired==4096&&producer_dma==2);source_left=0;
 ++channel;}
 Handle=rpc(0x408,{2,0,queues[0],queues[1]},1);assert(Handle>=0x10e770&&Handle<0x10e770+16*28);
 Destination=native.allocateBuffer(2176);assert(Destination);assert(rpc(2,{1,Buf,Destination,2176},1)==0x10e2d4);setup();invoke();assert(serialized==1&&dmas==1&&ld8(T+1)==1&&ld32(T+8)==1&&ld32(Ack+60)==1);
 invoke();assert(serialized==1&&dmas==1);unsigned ticks=0;while(ld32(Ack+60)!=2&&ticks++<128){clock+=6144u*128u;services.setEeCycle(clock);auto*m=native.advanceTo(clock);std::int16_t samples[4096];auto n=m->take(samples,2048);captured.insert(captured.end(),samples,samples+2*n);}assert(ld32(Ack+60)==2);assert(ticks<128);st8(T+2,0);invoke();assert(responses==1&&serialized==1&&ld8(T+1)==0&&ld32(T+8)==2);
 for(unsigned step=0;step<64;++step){clock+=6144u*128u;services.setEeCycle(clock);auto*m=native.advanceTo(clock);std::int16_t samples[4096];auto n=m->take(samples,2048);captured.insert(captured.end(),samples,samples+2*n);}
 Requested=0;st8(Record+80,0);st8(T+2,1);invoke();assert(serialized==2&&dmas==2&&ld32(T+8)==3);invoke();assert(serialized==2&&dmas==2);unsigned stop_ticks=0;while(ld32(Ack+60)!=4&&stop_ticks++<128){clock+=6144u*128u;services.setEeCycle(clock);auto*m=native.advanceTo(clock);std::int16_t samples[4096];auto n=m->take(samples,2048);captured.insert(captured.end(),samples,samples+2*n);}assert(ld32(Ack+60)==4&&stop_ticks<128);st8(T+2,0);invoke();assert(responses==2&&ld8(T+1)==0&&ld32(T+8)==4);

 const auto gain=[](int value){auto mul=[](int v,int g){const long long x=1ll*v*g;return int(x>=0?x/32768:-((-x+32767)/32768));};return mul(mul(mul(value,32767),32766),32766);};
 unsigned frames=0;bool ended=false;for(unsigned f=0;f<captured.size()/2;++f){int l=captured[2*f],r=captured[2*f+1];if(!l&&!r){if(frames)ended=true;continue;}assert(!ended);assert(frames<2048);assert(l==gain(10000+int(frames)));assert(r==gain(-(14000+int(frames))));++frames;}
 assert(frames==2048);std::cout<<"2048 exact asymmetric stereo frames through original PCM producer/deferred commit, EE pan/run packets, actual IRX queues/ACK and native mixer; no global handoff\n";
}
