#include <algorithm>
#include <functional>
#include <cassert>
#include <cstring>
#include <iostream>
#include <vector>
#include <stdexcept>
#include <string_view>
#include "ps2/cpu.hpp"
#include "bozo/native/compiled_libraries.h"
#include "cri_adxi_descriptor.hpp"
#include "../native_cri_real_cue_handoff.hpp"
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
unsigned T=0x10000,Buf=0x20000,Ack=Buf+2112;constexpr unsigned Record=0x8f2750;bool bridge_phase=false;unsigned bridge_serialized=0,bridge_responses=0;
unsigned Handle,Destination,Requested=1;std::vector<std::int16_t> captured;bool drop_dma=false;bozo::native::irx::CompiledLibraries *host;
unsigned serialized,responses,dmas,caches;bool retry;
void packet(Cpu&,unsigned);
constexpr unsigned P=0x8fa790,Vt=0x63000;unsigned Src=0,Data=0;
std::function<std::array<unsigned,4>(unsigned,std::initializer_list<unsigned>,unsigned)> rpc_words;
unsigned Dst=0;unsigned source_left=4096,source_retired=0,queue_id=0,producer_dma=0,commits=0;bool reject_dma=false,dma_busy=false;
void producer(Cpu&,unsigned);
void call(Cpu&,unsigned,unsigned);void unit_00AC(Cpu&,unsigned,unsigned);
void unit_00B0(Cpu&,unsigned,unsigned);
void unit_00B5(Cpu&c,unsigned e,unsigned){if(e==154){unsigned a=c.r[4].w[0],b=c.r[5].w[0],n=c.r[6].w[0];assert(a<=ram.size()&&n<=ram.size()-a&&b<=ram.size()&&n<=ram.size()-b);std::memcpy(ram.data()+a,ram.data()+b,n);set32(c.r[2],a);c.pc=c.r[31].w[0];return;}assert(e==158);unsigned a=c.r[4].w[0],n=c.r[6].w[0];assert(a<=ram.size()&&n<=ram.size()-a);std::memset(ram.data()+a,c.r[5].w[0],n);c.pc=c.r[31].w[0];}

void unit_00A8(Cpu&,unsigned,unsigned){throw std::runtime_error("unexpected producer diagnostic");}
void unit_00AE(Cpu&c,unsigned e,unsigned depth){switch(e){
#include "queue-dispatch.inc"
case 181:throw std::runtime_error("circular diagnostic");case 110:goto L_003B9670;case 111:goto L_003B9688;case 247:goto L_003BACE0;default:throw std::runtime_error("unexpected queue entry");}
L_003B9670:L_003B9688:c.pc=c.r[31].w[0];return;
L_003BA0D8:L_003BACE0:throw std::runtime_error("queue diagnostic");
#include "localqueue.inc"
#include "circular.inc"
}
void unit_00AF(Cpu&,unsigned,unsigned){throw std::runtime_error("unexpected encrypted/mono decoder");}
void unit_00AB(Cpu&c,unsigned e,unsigned depth){switch(e){case 10:goto L_003AC150;case 12:goto L_003AC170;case 13:goto L_003AC180;case 18:goto L_003AC278;default:throw std::runtime_error("scheduler entry");}
#include "job-release.inc"
#include "scheduler.inc"
}
void unit_00A6(Cpu&c,unsigned e,unsigned depth){switch(e){case 60:goto L_00398C60;case 64:goto L_00398D08;case 92:goto L_003990C8;case 94:goto L_00399108;case 95:goto L_00399110;default:throw std::runtime_error("decoder getter");}
#include "channels.inc"
#include "sample-total.inc"
#include "job-ack.inc"
#include "job-geometry.inc"
}
void publish(Cpu&c,unsigned depth){goto L_003A1BB0;
#include "publish.inc"
}
void bridge_packet(Cpu&c,unsigned depth){goto L_003BC298;
#include "bridge-packet.inc"
}
void bridge_response(Cpu&c,unsigned depth){goto L_003BC1F8;
#include "bridge-response.inc"
}
void bridge_create(Cpu&c,unsigned depth){goto L_003BC5D0;
#include "bridge-create.inc"
}

void call(Cpu&c,unsigned t,unsigned depth){unsigned ret=c.r[31].w[0];if(t==0x3bc298){++bridge_serialized;bridge_packet(c,depth);return;}if(t==0x3bc1f8){++bridge_responses;bridge_response(c,depth);return;}switch(t){case 0x3ba518:unit_00AE(c,216,depth);return;case 0x3ba8e8:unit_00AE(c,228,depth);return;case 0x3ba718:unit_00AE(c,221,depth);return;case 0x3ba4c8:unit_00AE(c,214,depth);return;case 0x3bb368:unit_00AE(c,298,depth);return;case 0x3bb690:unit_00AE(c,312,depth);return;case 0x3bb518:unit_00AE(c,306,depth);return;}if(t==0x3b7ab0){assert(c.r[4].w[0]==0&&c.r[5].w[0]==Buf&&c.r[6].w[0]==2112);++serialized;packet(c,depth);}else {assert(t==0x123400&&c.r[4].w[0]==0x55&&c.r[5].w[0]==Buf&&c.r[6].w[0]==2112);++responses;c.pc=ret;}}
void unit_0090(Cpu&c,unsigned e,unsigned){if(e==326){assert(c.r[4].w[0]==91);set32(c.r[2],dma_busy?0:unsigned(-1));}else if(e==384||e==390){++caches;}else if(e==328&&c.r[4].w[0]==P+28){assert(c.r[5].w[0]==1&&ld32(P+28)==Data&&ld32(P+36)==4096&&ld32(P+40)==0);++producer_dma;if(!reject_dma){auto view=host->allocatedBuffer(ld32(P+32),4096);std::memcpy(view.data(),ram.data()+Data,4096);}set32(c.r[2],reject_dma?0:91);}else {assert(e==328&&c.r[4].w[0]==T+48&&c.r[5].w[0]==1);assert(ld32(T+48)==Buf&&ld32(T+52)==Destination&&ld32(T+56)==2176&&ld32(T+60)==0);unsigned count=ld32(Buf);if(!bridge_phase){assert(count==1||count==3);unsigned last=Buf+16*count;assert(ld16(last)==2&&ld32(last+4)==Handle&&ld32(last+8)==Requested);if(count==3){assert(ld16(Buf+16)==9&&ld32(Buf+20)==Handle&&ld32(Buf+24)==0&&ld32(Buf+28)==unsigned(-15));assert(ld16(Buf+32)==9&&ld32(Buf+36)==Handle&&ld32(Buf+40)==1&&ld32(Buf+44)==15);}}++dmas;auto bytes=host->allocatedBuffer(Destination,2176);if(!drop_dma)std::memcpy(bytes.data(),ram.data()+Buf,2176);set32(c.r[2],73);}c.pc=c.r[31].w[0];}
void packet(Cpu&c,unsigned depth){goto L_003B7AB0;
#include "packet.inc"
}
void producer(Cpu&c,unsigned depth){goto L_003C0D10;
#include "producer.inc"
}
void decode(Cpu&c,unsigned depth){goto L_003C06D8;
#include "decode.inc"
}
void unit_00B0(Cpu&c,unsigned e,unsigned depth){if(e==33){decode(c,depth);return;}assert(e==92);producer(c,depth);}
void unit_00AC(Cpu&c,unsigned e,unsigned){if(e==396){unsigned op=c.r[4].w[0],in=c.r[5].w[0],n=c.r[6].w[0],out=c.r[7].w[0],nr=c.r[8].w[0];assert(op==0&&n==4&&nr==1);auto r=rpc_words(0x400,{ld32(in),ld32(in+4),ld32(in+8),ld32(in+12)},1);st32(out,r[0]);set32(c.r[2],r[0]);}else assert(e==402);c.pc=c.r[31].w[0];}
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

int main(int argc,char**argv){using namespace ps2;using namespace gen;
 assert(argc==4||argc==5);
 const std::string_view mode=argc==5?argv[4]:"";
 assert(mode.empty()||mode=="--drop-dma"||mode=="--skip-publication"||mode=="--zero-history"||
        mode=="--native-session-handoff"||mode=="--native-session-swap"||
        mode=="--shared-host-cues"||mode=="--shared-host-wrong-pause");
 const bool shared_host=mode=="--shared-host-cues"||mode=="--shared-host-wrong-pause";
 drop_dma=mode=="--drop-dma";const bool skip_publication=mode=="--skip-publication";
 std::ifstream ef(argv[2],std::ios::binary);std::vector<std::uint8_t> elf{std::istreambuf_iterator<char>(ef),{}};
 auto word=[&](unsigned p){assert(p+4<=elf.size());unsigned v;std::memcpy(&v,elf.data()+p,4);return v;};for(unsigned i=0;i<(elf[44]|unsigned(elf[45])<<8);++i){auto p=word(28)+i*32;if(word(p)!=1)continue;assert(word(p+8)<=ram.size()&&word(p+16)<=ram.size()-word(p+8)&&word(p+4)<=elf.size()&&word(p+16)<=elf.size()-word(p+4));std::memcpy(ram.data()+word(p+8),elf.data()+word(p+4),word(p+16));}
 std::ifstream pf(argv[3],std::ios::binary);std::vector<std::uint8_t> prefix{std::istreambuf_iterator<char>(pf),{}};assert(prefix.size()==16+2304+8192);std::vector<std::int16_t> reference(4096);std::memcpy(reference.data(),prefix.data()+16+2304,8192);

 std::ifstream f(argv[1],std::ios::binary);std::vector<std::uint8_t> image{std::istreambuf_iterator<char>(f),{}};assert(image.size()==0x16200);
 unsigned sources[2];const unsigned bases[2]={0x70000,0x75000};
 constexpr unsigned QT=0x90000,D=0x91000,J=0x8e1108+15*60,CompData=0xa0000;
 st32(0x8f3b68+24,0x3ba518);st32(0x8f3b68+28,0x3ba8e8);st32(0x8f3b68+32,0x3ba718);st32(0x8f3b68+36,0x3ba4c8);
 auto circular=[&](unsigned base,unsigned size){auto c=cpu();set32(c.r[4],base);set32(c.r[5],size);set32(c.r[6],192);unit_00AE(c,196,0);assert(c.pc==0xdeadbeef&&c.r[2].w[0]);return c.r[2].w[0];};
 auto acquire=[&](unsigned q,unsigned mode,unsigned count,unsigned d){auto c=cpu();set32(c.r[4],q);set32(c.r[5],mode);set32(c.r[6],count);set32(c.r[7],d);call(c,0x3ba518,0);assert(c.pc==0xdeadbeef&&ld32(d+4)==count);};
 auto commit=[&](unsigned q,unsigned mode,unsigned d){auto c=cpu();set32(c.r[4],q);set32(c.r[5],mode);set32(c.r[6],d);call(c,0x3ba718,0);assert(c.pc==0xdeadbeef);};
 for(unsigned ch=0;ch<2;++ch)sources[ch]=circular(bases[ch],16384);
 unsigned compressed=circular(CompData,4096);acquire(compressed,0,2304,0x64000);assert(ld32(0x64000)==CompData);std::memcpy(ram.data()+CompData,prefix.data()+16,2304);commit(compressed,1,0x64000);
 st32(QT+4,D);st32(QT+8,compressed);st32(QT+12,sources[0]);st32(QT+16,sources[1]);unsigned original_total=0;std::memcpy(&original_total,prefix.data()+12,4);assert(original_total>=2048);st32(D+24,original_total);st8(D+14,2);std::memset(ram.data()+0x8e1108,0,16*60);std::memcpy(ram.data()+J+40,prefix.data(),12);if(mode=="--zero-history")std::memset(ram.data()+J+40,0,8);st32(J,1);st32(0x8fb3e4,0);st32(0x8e1100,0);
 for(unsigned job=0;job<8;++job){acquire(compressed,1,288,QT+20);for(unsigned ch=0;ch<2;++ch){unsigned desc=QT+28+ch*8;acquire(sources[ch],0,512,desc);unsigned addr=ld32(desc);assert(addr==bases[ch]+job*512);std::memset(ram.data()+addr,0xa5,512);}
 st32(J+12,1);st32(J+20,2);st32(J+24,ld32(QT+20));st32(J+28,16);st32(J+32,ld32(QT+28));st32(J+36,ld32(QT+36));auto decode_cpu=cpu();unit_00AB(decode_cpu,18,0);assert(decode_cpu.pc==0xdeadbeef&&decode_cpu.r[29].w[0]==0x1f00000&&ld32(J+12)==3&&ld32(J+16)==16);
 for(unsigned f=0;f<256;++f)for(unsigned ch=0;ch<2;++ch)assert(std::int16_t(ld16(bases[ch]+job*512+2*f))==reference[2*(job*256+f)+ch]);
 st32(D+148,288);st32(D+144,256);st32(D+4,3);st32(D+8,J);st32(D+140,1);assert(ld32(J+12)==3);auto c=cpu();set32(c.r[4],QT);if(skip_publication)c.pc=c.r[31].w[0];else publish(c,0);assert(c.pc==0xdeadbeef&&c.r[29].w[0]==0x1f00000);assert(ld32(QT+52)==(job+1)*256&&ld32(QT+48)==(job+1)*288);assert(ld32(D+4)==0&&ld32(D+140)==0&&ld32(J+12)==0);}
 assert(ld32(compressed+12)==0&&ld32(compressed+16)==4096);for(auto q:sources)assert(ld32(q+12)==4096&&ld32(q+16)==12288);
 if(mode=="--native-session-handoff"||mode=="--native-session-swap") {
  constexpr unsigned handoff_desc=0x64200;
  cue_handoff::ReadyPair ready{};
  cue_handoff::QueueOwner owner{{bases[0],bases[1]},1};
  for(unsigned ch=0;ch<2;++ch) {
   acquire(sources[ch],1,4096,handoff_desc+8*ch);
   ready[ch]={ld32(handoff_desc+8*ch),ld32(handoff_desc+8*ch+4)};
  }
  if(mode=="--native-session-swap") {
   std::swap(ready[0],ready[1]);
   std::swap(owner.addresses[0],owner.addresses[1]);
  }
  // No original worker, bridge, or IOP host is constructed in this branch.
  cue_handoff::qualify([&]{return descriptor(image);},ram,ready,owner,reference,[&]{
   for(unsigned ch=0;ch<2;++ch) {
    commit(sources[ch],0,handoff_desc+8*ch);
    assert(ld32(sources[ch]+12)==0&&ld32(sources[ch]+16)==16384);
   }
  });
  std::cout<<"2048 stereo frames decoded by original ADX code -> one native CRI Session; exact PCM, pause/stop/reset/reopen\n";
  return 0;
 }
 bozo::libs::Libraries services(ram.data(),ram.size());services.printOutput=false;bozo::native::irx::CompiledLibraries native(services,0x120000);host=&native;std::uint64_t clock=123456;services.setEeCycle(clock);native.advanceTo(clock);native.addImage(descriptor(image));assert(native.startImage("cri_adxi.irx;1")>=0);
 rpc_words=[&](unsigned method,std::initializer_list<unsigned> words,unsigned replies){std::array<unsigned,4> bytes{};unsigned off=0;for(auto w:words)bytes[off++]=w;bozo::libs::Guest guest(reinterpret_cast<std::uint8_t*>(bytes.data()),16);services.sif.servers.at(0x90000200)(services,guest,{method,0,off*4,0,replies*4});return bytes;};
 auto rpc=[&](unsigned m,std::initializer_list<unsigned>w,unsigned n=0){return rpc_words(m,w,n)[0];};
 rpc(0x40c,{48000},1);
 const unsigned scratch=shared_host?4096:2048;
 const auto pool=native.allocateBuffer(scratch);assert(pool);rpc(0x40a,{scratch/1024,pool,scratch});unsigned queues[2],locals[2],buffers[2];
 unsigned channel=0;for(auto&i:queues){auto buffer=native.allocateBuffer(4096);assert(buffer);buffers[channel]=buffer;auto descriptors=native.allocateBuffer(256);assert(descriptors);i=rpc(0x422,{1,descriptors,256},1);assert(i);queue_id=i;Src=sources[channel];Data=bases[channel];producer_dma=0;


 // Exact ELF-vtable metadata, original constructor and operations; no synthetic ring.
 st32(0x8f7ba0+24,0x3bb368);st32(0x8f7ba0+28,0x3bb690);st32(0x8f7ba0+32,0x3bb518);
 auto create=cpu();set32(create.r[4],1);set32(create.r[5],0x80000+channel*256);set32(create.r[6],256);unit_00AE(create,262,0);Dst=locals[channel]=create.r[2].w[0];assert(Dst);
 st32(0x64000,buffer);st32(0x64004,4096);auto seed=cpu();set32(seed.r[4],Dst);set32(seed.r[5],0);set32(seed.r[6],0x64000);call(seed,0x3bb518,0);
 auto bind=cpu();set32(bind.r[4],Dst);set32(bind.r[5],i);set32(bind.r[6],1);bridge_create(bind,0);assert(bind.r[2].w[0]==0x8f89d0+channel*20);
 st8(P,1);st8(P+1,1);st8(P+2,0);st32(P+4,Src);st32(P+8,Dst);st32(P+56,64);
 auto produce=[&]{auto c=cpu();set32(c.r[4],P);worker(c,0);assert(c.pc==0xdeadbeef&&c.r[29].w[0]==0x1f00000);};
 reject_dma=true;produce();assert(producer_dma==1&&ld8(P+2)==0&&ld32(Src+16)==12288);
 reject_dma=false;produce();assert(producer_dma==2&&ld8(P+2)==1&&ld32(Src+16)==12288);
 assert(rpc(0x429,{queue_id,1},1)==0);
 dma_busy=true;produce();assert(ld8(P+2)==1&&ld32(Src+16)==12288&&producer_dma==2);dma_busy=false;
 produce();assert(ld8(P+2)==0&&ld32(Src+16)==16384);assert(rpc(0x429,{queue_id,1},1)==0); // local ready is NOT native publication
 produce();assert(ld8(P+2)==0&&ld32(Src+16)==16384&&producer_dma==2);
 ++channel;}
 // Slot0: original descriptor serializer/pump, actual IRX bridge consumer and ACK.
 unsigned BridgeDestination=0;bridge_phase=true;T=0x11000;Buf=0x30000;Ack=Buf+2112;Destination=native.allocateBuffer(2176);BridgeDestination=Destination;assert(rpc(2,{0,Buf,Destination,2176},1)==0x10e290);rpc(0x403,{});
 st8(T,1);st8(T+2,1);st32(T+12,Buf);st32(T+16,2112);st32(T+20,Ack);st32(T+24,Destination);st32(T+28,2176);st32(T+32,0x3bc1f8);st32(T+36,0);st32(T+40,0x3bc298);st32(T+44,0);st32(0x8e84ac,1);
 invoke();assert(bridge_serialized==1&&ld32(Buf)==2);invoke();assert(bridge_serialized==1);
 unsigned bridge_ticks=0;while(ld32(Ack+60)!=2&&bridge_ticks++<128){clock+=6144u*128u;services.setEeCycle(clock);native.advanceTo(clock);}assert(ld32(Ack+60)==2);st8(T+2,0);invoke();assert(bridge_responses==1);
 assert(rpc(0x429,{queues[0],1},1)==4096&&rpc(0x429,{queues[1],1},1)==4096);
 bridge_phase=false;T=0x10000;Buf=0x20000;Ack=Buf+2112;
 Handle=rpc(0x408,{2,0,queues[0],queues[1]},1);assert(Handle>=0x10e770&&Handle<0x10e770+16*28);
 if(shared_host) {
  // The other cue already owns the two descriptor queues above. Add a native
  // circular queue for exactly one selected cue, to this SAME mixer and host.
  constexpr unsigned selected_bytes=16384;
  const auto storage=native.allocateBuffer(selected_bytes);assert(storage);
  const auto selected_queue=rpc(0x420,{storage,selected_bytes,0},1);
  assert(selected_queue&&selected_queue!=queues[0]&&selected_queue!=queues[1]);
  const auto span=rpc_words(0x426,{selected_queue,0,selected_bytes},2);
  assert(span[0]==storage&&span[1]==selected_bytes);
  auto bytes=native.allocatedBuffer(span[0],span[1]);
  for(unsigned f=0;f<selected_bytes/2;++f) {
   const auto sample=std::uint16_t(f%128<64?12000:-12000);
   bytes[2*f]=std::uint8_t(sample);bytes[2*f+1]=std::uint8_t(sample>>8);
  }
  rpc(0x428,{selected_queue,1,span[0],span[1]});
  const auto selected=rpc(0x408,{1,0,selected_queue,0},1);
  assert(selected>=0x10e770&&selected<0x10e770+16*28&&selected!=Handle);
  const auto wire=native.allocateBuffer(2176);assert(wire);
  const auto record=rpc(2,{1,Buf,wire,2176},1);assert(record==0x10e2d4);
  unsigned sequence=0;
  using Command=std::array<unsigned,4>;
  auto step=[&]{
   clock+=6144u*64u;services.setEeCycle(clock);
   auto*m=native.advanceTo(clock);
   std::int16_t samples[4096];const auto n=m->take(samples,2048);
   captured.insert(captured.end(),samples,samples+2*n);
  };
  auto command=[&](std::initializer_list<Command> entries) {
   assert(ld32(Ack+60)==sequence);
   auto packet=native.allocatedBuffer(wire,2176);
   auto put=[&](unsigned p,unsigned v){for(unsigned byte=0;byte<4;++byte)packet[p+byte]=std::uint8_t(v>>(byte*8));};
   std::fill(packet.begin(),packet.begin()+2112,0);
   put(0,entries.size());unsigned offset=16;
   for(const auto &entry:entries)for(auto word:entry){put(offset,word);offset+=4;}
   put(2172,sequence+1);
   unsigned ticks=0;
   while(ld32(Ack+60)!=sequence+2&&ticks++<128)step();
   assert(ld32(Ack+60)==sequence+2);sequence+=2;
  };
  command({{9,Handle,0,unsigned(-15)},{9,Handle,1,15},{9,selected,0,unsigned(-15)},
           {0,Handle,0,0},{0,selected,0,0}});
  for(unsigned n=0;n<4;++n)step();
  const auto pause_target=mode=="--shared-host-wrong-pause"?Handle:selected;
  command({{2,pause_target,0,0}}); // native pause, not the other cue
  const auto peer_bytes=rpc(0x429,{queues[1],1},1);
  assert(peer_bytes>0&&peer_bytes<4096); // peer still actively consuming
  const auto paused_bytes=rpc(0x429,{selected_queue,1},1);
  assert(paused_bytes>0&&paused_bytes<selected_bytes);
  for(unsigned n=0;n<96;++n)step();
  assert(rpc(0x429,{selected_queue,1},1)==paused_bytes);
  assert(rpc(0x429,{queues[0],1},1)==0&&rpc(0x429,{queues[1],1},1)==0);
  // Auxiliary cue goes to left only. Every stock right sample must match
  // reference contiguously while pause/drain/service continues.
  std::vector<std::int16_t> heard_right,expected_right;
  for(std::size_t f=0;f<captured.size()/2;++f)heard_right.push_back(captured[2*f+1]);
  for(std::size_t f=0;f<reference.size()/2;++f)expected_right.push_back(cue_handoff::integer_mix(reference[2*f+1]));
  const auto right_match=std::search(heard_right.begin(),heard_right.end(),expected_right.begin(),expected_right.end());
  assert(right_match!=heard_right.end());
  assert(std::all_of(heard_right.begin(),right_match,[](auto sample){return sample==0;}));
  assert(std::all_of(right_match+expected_right.size(),heard_right.end(),[](auto sample){return sample==0;}));
  captured.clear();
  for(unsigned n=0;n<16;++n)step();
  assert(!captured.empty()&&std::all_of(captured.begin(),captured.end(),[](auto sample){return sample==0;}));
  captured.clear();
  command({{2,selected,1,0}}); // genuine ACK on resuming only the selected handle
  for(unsigned n=0;n<32;++n)step();
  assert(rpc(0x429,{selected_queue,1},1)<paused_bytes);
  bool heard_left=false;
  for(std::size_t f=0;f<captured.size()/2;++f) {
   assert(captured[2*f+1]==0);
   heard_left|=captured[2*f]==cue_handoff::integer_mix(12000);
  }
  assert(heard_left);
  command({{1,selected,0,0}});
  rpc(0x409,{selected});rpc(0x423,{selected_queue});
  assert(native.freeBuffer(storage));
  command({{1,Handle,0,0}}); // old stream handle still usable after retirement
  rpc(3,{record});assert(native.freeBuffer(wire));
  // The original local descriptor producer remains able to reclaim its own
  // consumed queue spans through the original slot-0 serializer and response.
  bridge_phase=true;T=0x11000;Buf=0x30000;Ack=Buf+2112;Destination=BridgeDestination;
  st8(T+2,1);invoke();assert(bridge_serialized==2&&ld32(Buf)==0);
  unsigned ticks=0;
  while(ld32(Ack+60)!=4&&ticks++<128)step();
  assert(ld32(Ack+60)==4);st8(T+2,0);invoke();assert(bridge_responses==2);
  for(unsigned ch=0;ch<2;++ch){
   auto c=cpu();set32(c.r[4],locals[ch]);set32(c.r[5],0);set32(c.r[6],4096);
   set32(c.r[7],0x64000);call(c,0x3bb368,0);
   assert(ld32(0x64000)==buffers[ch]&&ld32(0x64004)==4096);
   auto r=cpu();set32(r.r[4],locals[ch]);set32(r.r[5],0);set32(r.r[6],0x64000);call(r,0x3bb690,0);
  }
  std::cout<<"same actual CRI host: original stereo descriptor cue plus native circular cue; targeted pause/ACK/retirement preserves peer samples and spans\n";
  return 0;
 }
 Destination=native.allocateBuffer(2176);assert(Destination);assert(rpc(2,{1,Buf,Destination,2176},1)==0x10e2d4);setup();invoke();assert(serialized==1&&dmas==1&&ld8(T+1)==1&&ld32(T+8)==1&&ld32(Ack+60)==1);
 invoke();assert(serialized==1&&dmas==1);unsigned ticks=0;while(ld32(Ack+60)!=2&&ticks++<128){clock+=6144u*128u;services.setEeCycle(clock);auto*m=native.advanceTo(clock);std::int16_t samples[4096];auto n=m->take(samples,2048);captured.insert(captured.end(),samples,samples+2*n);}assert(ld32(Ack+60)==2);assert(ticks<128);st8(T+2,0);invoke();assert(responses==1&&serialized==1&&ld8(T+1)==0&&ld32(T+8)==2);
 for(unsigned step=0;step<64;++step){clock+=6144u*128u;services.setEeCycle(clock);auto*m=native.advanceTo(clock);std::int16_t samples[4096];auto n=m->take(samples,2048);captured.insert(captured.end(),samples,samples+2*n);}
 Requested=0;st8(Record+80,0);st8(T+2,1);invoke();assert(serialized==2&&dmas==2&&ld32(T+8)==3);invoke();assert(serialized==2&&dmas==2);unsigned stop_ticks=0;while(ld32(Ack+60)!=4&&stop_ticks++<128){clock+=6144u*128u;services.setEeCycle(clock);auto*m=native.advanceTo(clock);std::int16_t samples[4096];auto n=m->take(samples,2048);captured.insert(captured.end(),samples,samples+2*n);}assert(ld32(Ack+60)==4&&stop_ticks<128);st8(T+2,0);invoke();assert(responses==2&&ld8(T+1)==0&&ld32(T+8)==4);

 // Empty request after consumption returns native-free spans through original response.
 bridge_phase=true;T=0x11000;Buf=0x30000;Ack=Buf+2112;Destination=BridgeDestination;st8(T+2,1);invoke();assert(bridge_serialized==2&&ld32(Buf)==0);invoke();assert(bridge_serialized==2);
 unsigned returned_ticks=0;while(ld32(Ack+60)!=4&&returned_ticks++<128){clock+=6144u*128u;services.setEeCycle(clock);native.advanceTo(clock);}assert(ld32(Ack+60)==4);st8(T+2,0);invoke();assert(bridge_responses==2);
 for(unsigned ch=0;ch<2;++ch){auto c=cpu();set32(c.r[4],locals[ch]);set32(c.r[5],0);set32(c.r[6],4096);set32(c.r[7],0x64000);call(c,0x3bb368,0);assert(ld32(0x64000)==buffers[ch]&&ld32(0x64004)==4096);auto r=cpu();set32(r.r[4],locals[ch]);set32(r.r[5],0);set32(r.r[6],0x64000);call(r,0x3bb690,0);}
 std::vector<std::int16_t> expected;for(auto sample:reference)expected.push_back(cue_handoff::integer_mix(sample));
 assert(std::any_of(expected.begin(),expected.end(),[](auto v){return v!=0;}));
 auto matched=std::search(captured.begin(),captured.end(),expected.begin(),expected.end());assert(matched!=captured.end()&&((matched-captured.begin())%2)==0);
 assert(std::all_of(captured.begin(),matched,[](auto v){return v==0;}));assert(std::all_of(matched+expected.size(),captured.end(),[](auto v){return v==0;}));
 std::cout<<"2048 ADX stereo frames through original slot15 scheduler/decoder/publication/circular queues/PCM producer/slot0 bridge and EE pan/run packets, actual IRX queues/ACK and native mixer; no global handoff\n";
}
