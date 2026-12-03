#include <algorithm>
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
#include "at1_native_music.hpp"
#include "ps2/native_lossless_game.hpp"
#include "original_music_replacement_fixture.hpp"
#include <span>
namespace ps2 {alignas(16) std::uint8_t g_ram[32*1024*1024]{};std::uint8_t g_spr[16384]{};}
namespace proof {using namespace ps2;
std::span<unsigned char> ram(ps2::g_ram,32*1024*1024);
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

namespace gen {using namespace proof;constexpr unsigned kMaxDepth=192,kUnwind=1;
unsigned T=0x10000,Buf=0x20000,Ack=Buf+2112;constexpr unsigned Record=0x8f2750;bool bridge_phase=false;unsigned bridge_serialized=0,bridge_responses=0;
unsigned Handle,Destination,Requested=1;std::vector<std::int16_t> captured;bool drop_dma=false;bozo::native::irx::CompiledLibraries *host;
unsigned serialized,responses,dmas,caches;bool retry;
std::vector<std::int16_t> raw_reference;bool expect_replacement=false;
void completion_hook(Cpu&c){auto before=c;const auto d=c.r[16].w[0],j=ld32(d+8),offset=ld32(d+136);assert(offset<=1792);
 for(unsigned i=0;i<256;++i)for(unsigned ch=0;ch<2;++ch)assert(std::int16_t(ld16(ld32(j+32+ch*4)+2*i))==raw_reference[2*(offset+i)+ch]);
 ps2::at1_native_music::replacement_observe(c,0x399688);assert(!std::memcmp(&before,&c,sizeof c));
 assert(ps2::at1_native_music::replacement_stats().frames==(expect_replacement?offset+256:0));}
void packet(Cpu&,unsigned);
constexpr unsigned P=0x8fa790,Vt=0x63000;unsigned Src=0,Data=0;
std::function<std::array<unsigned,4>(unsigned,std::initializer_list<unsigned>,unsigned)> rpc_words;
unsigned Dst=0;unsigned source_left=4096,source_retired=0,queue_id=0,producer_dma=0,commits=0;bool reject_dma=false,dma_busy=false;
void producer(Cpu&,unsigned);void game_capacity(Cpu&,unsigned);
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
void unit_00AB(Cpu&c,unsigned e,unsigned depth){switch(e){case 5:goto L_003AC078;case 6:goto L_003AC0A8;case 7:goto L_003AC0D8;case 8:goto L_003AC108;case 4:goto L_003AC070;case 11:goto L_003AC168;case 10:goto L_003AC150;case 12:goto L_003AC170;case 13:goto L_003AC180;case 18:goto L_003AC278;default:throw std::runtime_error("scheduler entry");}
#include "job-arm.inc"
#include "job-state.inc"
#include "job-count.inc"
#include "job-release.inc"
#include "scheduler.inc"
}
void unit_00A6(Cpu&c,unsigned e,unsigned depth){switch(e){case 57:goto L_00398C48;case 103:goto L_00399230;case 901:goto L_00398528;case 104:goto L_00399338;case 109:goto L_003993F8;case 115:goto L_00399580;case 900:goto L_00398558;case 60:goto L_00398C60;case 64:goto L_00398D08;case 92:goto L_003990C8;case 94:goto L_00399108;case 95:goto L_00399110;default:throw std::runtime_error("decoder getter");}
#include "source-address.inc"
#include "completion.inc"
#include "complete-notify.inc"
#include "channels.inc"
#include "sample-total.inc"
#include "job-ack.inc"
#include "job-geometry.inc"
}
void game_capacity(Cpu&c,unsigned depth){goto L_003A1728;
#include "game-capacity.inc"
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

void call(Cpu&c,unsigned t,unsigned depth){unsigned ret=c.r[31].w[0];if(t==0x3bc298){++bridge_serialized;bridge_packet(c,depth);return;}if(t==0x3bc1f8){++bridge_responses;bridge_response(c,depth);return;}switch(t){case 0x3a1728:game_capacity(c,depth);return;case 0x398528:unit_00A6(c,901,depth);return;case 0x398558:unit_00A6(c,900,depth);return;case 0x3ba518:unit_00AE(c,216,depth);return;case 0x3ba8e8:unit_00AE(c,228,depth);return;case 0x3ba718:unit_00AE(c,221,depth);return;case 0x3ba4c8:unit_00AE(c,214,depth);return;case 0x3bb368:unit_00AE(c,298,depth);return;case 0x3bb690:unit_00AE(c,312,depth);return;case 0x3bb518:unit_00AE(c,306,depth);return;}if(t==0x3b7ab0){assert(c.r[4].w[0]==0&&c.r[5].w[0]==Buf&&c.r[6].w[0]==2112);++serialized;packet(c,depth);}else {assert(t==0x123400&&c.r[4].w[0]==0x55&&c.r[5].w[0]==Buf&&c.r[6].w[0]==2112);++responses;c.pc=ret;}}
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

int main(int argc,char**argv){using namespace proof;using namespace gen;assert(argc==4||argc==5);const std::string_view mode=argc==5?argv[4]:"";assert(mode.empty()||mode=="--wrong-length"||mode=="--wrong-source");drop_dma=false;const bool skip_publication=false;expect_replacement=mode.empty();
 std::ifstream ef(argv[2],std::ios::binary);std::vector<std::uint8_t> elf{std::istreambuf_iterator<char>(ef),{}};
 auto word=[&](unsigned p){assert(p+4<=elf.size());unsigned v;std::memcpy(&v,elf.data()+p,4);return v;};for(unsigned i=0;i<(elf[44]|unsigned(elf[45])<<8);++i){auto p=word(28)+i*32;if(word(p)!=1)continue;assert(word(p+8)<=ram.size()&&word(p+16)<=ram.size()-word(p+8)&&word(p+4)<=elf.size()&&word(p+16)<=elf.size()-word(p+4));std::memcpy(ram.data()+word(p+8),elf.data()+word(p+4),word(p+16));}
 std::ifstream pf(argv[3],std::ios::binary);std::vector<std::uint8_t> prefix{std::istreambuf_iterator<char>(pf),{}};assert(prefix.size()==16+2304+8192+44);std::vector<std::int16_t> reference(4096);std::memcpy(reference.data(),prefix.data()+16+2304,8192);

 std::ifstream f(argv[1],std::ios::binary);std::vector<std::uint8_t> image{std::istreambuf_iterator<char>(f),{}};assert(image.size()==0x16200);
 bozo::libs::Libraries services(ram.data(),ram.size());services.printOutput=false;bozo::native::irx::CompiledLibraries native(services,0x120000);host=&native;std::uint64_t clock=123456;services.setEeCycle(clock);native.advanceTo(clock);native.addImage(descriptor(image));assert(native.startImage("cri_adxi.irx;1")>=0);
 rpc_words=[&](unsigned method,std::initializer_list<unsigned> words,unsigned replies){std::array<unsigned,4> bytes{};unsigned off=0;for(auto w:words)bytes[off++]=w;bozo::libs::Guest guest(reinterpret_cast<std::uint8_t*>(bytes.data()),16);services.sif.servers.at(0x90000200)(services,guest,{method,0,off*4,0,replies*4});return bytes;};
 auto rpc=[&](unsigned m,std::initializer_list<unsigned>w,unsigned n=0){return rpc_words(m,w,n)[0];};
 rpc(0x40c,{48000},1);const auto pool=native.allocateBuffer(2048);assert(pool);rpc(0x40a,{2,pool,2048});unsigned queues[2],locals[2],buffers[2],sources[2];const unsigned bases[2]={0x70000,0x75000};
 constexpr unsigned QT=0x90000,D=0x91000,J=0x8e1108+15*60,CompData=0xa0000;
 st32(0x8f3b68+24,0x3ba518);st32(0x8f3b68+28,0x3ba8e8);st32(0x8f3b68+32,0x3ba718);st32(0x8f3b68+36,0x3ba4c8);
 auto circular=[&](unsigned base,unsigned size){auto c=cpu();set32(c.r[4],base);set32(c.r[5],size);set32(c.r[6],192);unit_00AE(c,196,0);assert(c.pc==0xdeadbeef&&c.r[2].w[0]);return c.r[2].w[0];};
 auto acquire=[&](unsigned q,unsigned mode,unsigned count,unsigned d){auto c=cpu();set32(c.r[4],q);set32(c.r[5],mode);set32(c.r[6],count);set32(c.r[7],d);call(c,0x3ba518,0);assert(c.pc==0xdeadbeef&&ld32(d+4)==count);};
 auto commit=[&](unsigned q,unsigned mode,unsigned d){auto c=cpu();set32(c.r[4],q);set32(c.r[5],mode);set32(c.r[6],d);call(c,0x3ba718,0);assert(c.pc==0xdeadbeef);};
 for(unsigned ch=0;ch<2;++ch)sources[ch]=circular(bases[ch],16384);
 unsigned compressed=circular(CompData,4096);acquire(compressed,0,2304,0x64000);assert(ld32(0x64000)==CompData);std::memcpy(ram.data()+CompData,prefix.data()+16,2304);commit(compressed,1,0x64000);
 raw_reference=reference;if(expect_replacement)for(unsigned f=0;f<2048;++f){reference[2*f]=std::int16_t(1000+f);reference[2*f+1]=std::int16_t(-2000-int(f));}
 st32(QT+4,D);st32(QT+8,compressed);st32(QT+12,sources[0]);st32(QT+16,sources[1]);unsigned original_total=0;std::memcpy(&original_total,prefix.data()+12,4);assert(original_total>=2048);st32(D+24,original_total);st8(D+14,2);std::memset(ram.data()+0x8e1108,0,16*60);std::memcpy(ram.data()+J+40,prefix.data(),12);if(argc==5&&std::string_view(argv[4])=="--zero-history")std::memset(ram.data()+J+40,0,8);st32(J,1);st32(0x8fb3e4,0);st32(0x8e1100,0);
 // Explicitly supplied start/header observations, not execution of AFS startup.
 constexpr unsigned H=0x68000,HEAD=0x69000;unsigned member=0;std::memcpy(&member,prefix.data()+16+2304+8192,4);std::memcpy(ram.data()+HEAD,prefix.data()+16+2304+8192+4,40);
 st32(H+4,QT);st32(D+8,J);st8(D+12,3);st8(D+13,4);st8(D+15,18);st32(D+16,32);st32(D+20,48000);st32(D+80,2);st32(D+84,18);st32(D+88,32);st32(D+120,0x3a1728);st32(D+124,QT);st32(D+128,0x398558);st32(D+132,D);
 auto manifest=std::string(argv[3])+(mode=="--wrong-length"?".wrong.manifest":".manifest");assert(original_music_fixture::configure(ps2::at1_native_music::retail_sha256,manifest));
 auto observe=cpu();set32(observe.r[4],H);set32(observe.r[5],0);set32(observe.r[6],member+(mode=="--wrong-source"?1:0));ps2::at1_native_music::replacement_observe(observe,0x3aa378);set32(observe.r[31],0x3aa408);ps2::at1_native_music::replacement_observe(observe,0x3a7968);
 set32(observe.r[16],H);set32(observe.r[17],0);set32(observe.r[18],member+(mode=="--wrong-source"?1:0));st8(H+1,1);ps2::at1_native_music::replacement_observe(observe,0x3aa4a8);set32(observe.r[16],QT);ps2::at1_native_music::replacement_observe(observe,0x3a13d4);
 st32(observe.r[29].w[0],HEAD);st32(observe.r[29].w[0]+4,40);set32(observe.r[16],compressed);set32(observe.r[19],QT);set32(observe.r[18],D);set32(observe.r[17],40);ps2::at1_native_music::replacement_observe(observe,0x3a1608);assert(ps2::at1_native_music::replacement_stats().headers==(expect_replacement?1u:0u));
 for(unsigned job=0;job<8;++job){acquire(compressed,1,288,QT+20);for(unsigned ch=0;ch<2;++ch)std::memset(ram.data()+bases[ch]+job*512,0xa5,512);
 // Supply compressed source lease/format/owner capacity; original game callback leases PCM queues and the original service creates the job.
 st32(D+4,1);st32(D+8,J);st32(D+72,ld32(QT+20));st32(D+76,288/18);st32(D+80,2);st32(D+84,18);st32(D+88,32);st32(D+92,bases[0]);st32(D+96,8192);st32(D+100,(bases[1]-bases[0])/2);st32(D+64,8192);st32(D+68,(bases[1]-bases[0])/2);st32(D+120,0x3a1728);st32(D+124,QT);st32(QT+56,256);st32(QT+60,original_total);st32(QT+64,job*256);st32(D+128,0x398558);st32(D+132,D);st32(D+144,0xdead);st32(D+148,0xbeef);
 // Busy job cannot be stolen, decoded or notify: only an idle lease may be armed.
 st32(J+12,1);std::array<unsigned char,240> before_owner;std::array<unsigned char,60> before_job;std::memcpy(before_owner.data(),ram.data()+D,240);std::memcpy(before_job.data(),ram.data()+J,60);auto busy=cpu();set32(busy.r[4],D);unit_00A6(busy,115,0);assert(busy.pc==0xdeadbeef&&!std::memcmp(before_owner.data(),ram.data()+D,240)&&!std::memcmp(before_job.data(),ram.data()+J,60));st32(J+12,0);
 assert(ld32(D+140)==0);auto complete=cpu();set32(complete.r[4],D);if(!(argc==5&&std::string_view(argv[4])=="--skip-completion"))unit_00A6(complete,115,0);else complete.pc=complete.r[31].w[0];
 assert(complete.pc==0xdeadbeef&&complete.r[29].w[0]==0x1f00000);assert(ld32(D+144)==256&&ld32(D+148)==288&&ld32(D+4)==3&&ld32(D+140)==256&&ld32(D+136)==(job+1)*256&&ld32(J+12)==0);
 assert(ld32(J+20)==2&&ld32(J+24)==ld32(QT+20)&&ld32(J+28)==16&&ld32(J+32)==ld32(QT+28)&&ld32(J+36)==ld32(QT+36)&&ld32(J+16)==16);assert(ld32(D+104)==job*256&&ld32(D+108)==256&&ld32(D+112)==original_total-job*256);
 for(unsigned f=0;f<256;++f)for(unsigned ch=0;ch<2;++ch)assert(std::int16_t(ld16(bases[ch]+job*512+2*f))==reference[2*(job*256+f)+ch]);
 // A second service poll must not notify or retire the completed job again.
 auto again=cpu();set32(again.r[4],D);unit_00A6(again,115,0);assert(again.pc==0xdeadbeef&&ld32(D+136)==(job+1)*256&&ld32(D+140)==256);
 auto c=cpu();set32(c.r[4],QT);if(skip_publication)c.pc=c.r[31].w[0];else publish(c,0);assert(c.pc==0xdeadbeef&&c.r[29].w[0]==0x1f00000);assert(ld32(QT+52)==(job+1)*256&&ld32(QT+48)==(job+1)*288);assert(ld32(D+4)==0&&ld32(D+140)==0&&ld32(J+12)==0);}
 assert(ld32(compressed+12)==0&&ld32(compressed+16)==4096);for(auto q:sources)assert(ld32(q+12)==4096&&ld32(q+16)==12288);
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
 Destination=native.allocateBuffer(2176);assert(Destination);assert(rpc(2,{1,Buf,Destination,2176},1)==0x10e2d4);setup();invoke();assert(serialized==1&&dmas==1&&ld8(T+1)==1&&ld32(T+8)==1&&ld32(Ack+60)==1);
 invoke();assert(serialized==1&&dmas==1);unsigned ticks=0;while(ld32(Ack+60)!=2&&ticks++<128){clock+=6144u*128u;services.setEeCycle(clock);auto*m=native.advanceTo(clock);std::int16_t samples[4096];auto n=m->take(samples,2048);captured.insert(captured.end(),samples,samples+2*n);}assert(ld32(Ack+60)==2);assert(ticks<128);st8(T+2,0);invoke();assert(responses==1&&serialized==1&&ld8(T+1)==0&&ld32(T+8)==2);
 for(unsigned step=0;step<64;++step){clock+=6144u*128u;services.setEeCycle(clock);auto*m=native.advanceTo(clock);std::int16_t samples[4096];auto n=m->take(samples,2048);captured.insert(captured.end(),samples,samples+2*n);}
 Requested=0;st8(Record+80,0);st8(T+2,1);invoke();assert(serialized==2&&dmas==2&&ld32(T+8)==3);invoke();assert(serialized==2&&dmas==2);unsigned stop_ticks=0;while(ld32(Ack+60)!=4&&stop_ticks++<128){clock+=6144u*128u;services.setEeCycle(clock);auto*m=native.advanceTo(clock);std::int16_t samples[4096];auto n=m->take(samples,2048);captured.insert(captured.end(),samples,samples+2*n);}assert(ld32(Ack+60)==4&&stop_ticks<128);st8(T+2,0);invoke();assert(responses==2&&ld8(T+1)==0&&ld32(T+8)==4);

 // Empty request after consumption returns native-free spans through original response.
 bridge_phase=true;T=0x11000;Buf=0x30000;Ack=Buf+2112;Destination=BridgeDestination;st8(T+2,1);invoke();assert(bridge_serialized==2&&ld32(Buf)==0);invoke();assert(bridge_serialized==2);
 unsigned returned_ticks=0;while(ld32(Ack+60)!=4&&returned_ticks++<128){clock+=6144u*128u;services.setEeCycle(clock);native.advanceTo(clock);}assert(ld32(Ack+60)==4);st8(T+2,0);invoke();assert(bridge_responses==2);
 for(unsigned ch=0;ch<2;++ch){auto c=cpu();set32(c.r[4],locals[ch]);set32(c.r[5],0);set32(c.r[6],4096);set32(c.r[7],0x64000);call(c,0x3bb368,0);assert(ld32(0x64000)==buffers[ch]&&ld32(0x64004)==4096);auto r=cpu();set32(r.r[4],locals[ch]);set32(r.r[5],0);set32(r.r[6],0x64000);call(r,0x3bb690,0);}
 const auto gain=[](int value){auto mul=[](int v,int g){const long long x=1ll*v*g;return int(x>=0?x/32768:-((-x+32767)/32768));};return mul(mul(mul(value,32767),32766),32766);};
 std::vector<std::int16_t> expected;for(auto sample:reference)expected.push_back(gain(sample));
 assert(std::any_of(expected.begin(),expected.end(),[](auto v){return v!=0;}));
 auto matched=std::search(captured.begin(),captured.end(),expected.begin(),expected.end());assert(matched!=captured.end()&&((matched-captured.begin())%2)==0);
 assert(std::all_of(captured.begin(),matched,[](auto v){return v==0;}));assert(std::all_of(matched+expected.size(),captured.end(),[](auto v){return v==0;}));
 std::cout<<"2048 real-disc ADX stereo frames through source-bound WAV completion replacement/original state1 service/game capacity/job/decoder/publication/circular queues/PCM producer/slot0 bridge and EE pan/run packets, actual IRX queues/ACK and native mixer; no global handoff\n";
}
