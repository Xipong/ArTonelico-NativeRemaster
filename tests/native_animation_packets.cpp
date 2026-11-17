// Authored isolated fixture main. Original renderer is extracted at test time.
#include "at1_owned_hse_translation.hpp"
using Bytes=std::vector<unsigned char>;
int main(int argc,char**argv){using namespace ps2;assert(argc==3);
 std::ifstream ef(argv[2],std::ios::binary);Bytes elf{std::istreambuf_iterator<char>(ef),{}};assert(elf.size()==9974324);
 // Pinned ELF PT_LOAD used by this source revision; preserve real draw constants.
 std::memcpy(ram.data()+0x100000,elf.data()+0x1000,9938616);
 std::ifstream f(argv[1],std::ios::binary);Bytes h{std::istreambuf_iterator<char>(f),{}};
 assert(h.size()==3168);gen::data_size=h.size();std::memcpy(&ram[0x200000],h.data(),h.size());
 Cpu c{};c.vu0.vf[0].w[3]=0x3f800000;set32(c.r[29],0x1f00000);set32(c.r[31],0xdeadbeef);set32(c.r[4],0x10000);set32(c.r[5],0x11000);set32(c.r[6],0);set32(c.r[7],0x12000);c.budget=10000000;gen::unit_000A(c,225,0);assert(c.pc==0xdeadbeef);
 constexpr unsigned object=0x13000,display=0xae0000-5696,packets=0x1800000;
 set32(c.r[4],object);set32(c.r[31],0xdeadbeef);c.budget=1000000;gen::unit_0009(c,119,0);assert(c.pc==0xdeadbeef);
 set32(c.r[4],object);set32(c.r[5],0);set32(c.r[6],0);set32(c.r[31],0xdeadbeef);gen::unit_0009(c,123,0);assert(c.pc==0xdeadbeef);
 assert(ld32(object+8)==0x10000&&ld16(object+124)==0&&ld16(object+126)==0&&ld16(object+128)==0);
 for(unsigned i=0;i<32;++i)assert(ld16(object+52+i*2)==(i<5?2662+i:65535));
 for(unsigned i=116;i<=119;++i)assert(ld8(object+i)==128);
 assert(ld32(object+140)==0x3f800000&&ld32(object+144)==0x3f800000);
 st16(object+14,224);st32(object+16,100); // isolated presentation placement only
 auto render=[&](unsigned x){
  st16(object+12,x);st32(display,packets);st32(display+48,7);std::fill(ram.begin()+packets,ram.begin()+packets+65536,0);
  set32(c.r[4],object);set32(c.r[31],0xdeadbeef);c.budget=10000000;gen::draw(c,146,0);assert(c.pc==0xdeadbeef&&c.r[29].w[0]==0x1f00000);
  const auto n=ld32(display)-packets;assert(n==13*112);assert(ld16(object+126)==0&&ld16(object+128)==0);
  return Bytes(ram.begin()+packets,ram.begin()+packets+n);
 };
 const auto a=render(320),b=render(322),reference=render(321);Bytes mid;
 using namespace at1::owned_hse_translation;
 const Identity key{gen::actor_generation,1,1,object,0x126328,0,0,0};
 auto frame=[&](Bytes bytes,unsigned tick,unsigned time,unsigned ack){return Frame{key,tick,time,ack,std::move(bytes)};};
 Pair pair;assert(!pair.push(frame(a,1,100000000,1)));assert(pair.push(frame(b,2,116666666,2)));
 assert(pair.sample(108333333,mid)&&mid==reference);
 assert(pair.sample(100000000,mid)&&mid==a);assert(pair.sample(116666666,mid)&&mid==b);
 for(unsigned hz:{60u,75u,120u,144u,165u,240u}){
  const unsigned period=(1000000000u+hz-1)/hz;
  for(unsigned t=0;t<=16666666;t+=period){assert(pair.sample(100000000+t,mid));
   for(unsigned p=0;p<a.size();p+=112)for(unsigned off:{64u,96u}){unsigned x,y;std::memcpy(&x,a.data()+p+off,4);std::memcpy(&y,mid.data()+p+off,4);assert(y==x+32ull*t/16666666);}
   assert(ld16(object+126)==0&&ld16(object+128)==0);
  }
 }
 const auto owned=mid;std::fill(ram.begin()+packets,ram.begin()+packets+a.size(),0);assert(mid==owned);
 assert(!pair.sample(99999999,mid)&&mid==owned);assert(!pair.sample(116666667,mid)&&mid==owned);
 for(unsigned fault=0;fault<17;++fault){
  pair.reset();assert(!pair.push(frame(a,1,100000000,1)));auto next=frame(b,2,116666666,2);
  switch(fault){case 0:++next.identity.actor_generation;break;case 1:++next.identity.resource_generation;break;case 2:++next.identity.camera_generation;break;
   case 3:++next.identity.actor;break;case 4:++next.identity.cel;break;case 5:++next.source_tick;break;case 6:next.source_time_ns=100000000;break;
   case 7:next.source_time_ns=200000001;break;case 8:next.presented_frame=1;break;case 9:next.bytes[48]^=1;break;case 10:next.bytes[32]^=1;break;
   case 11:next.bytes.pop_back();break;case 12:{unsigned x=60000;std::memcpy(next.bytes.data()+64,&x,4);break;}
   case 13:next.bytes[0]^=1;break;case 14:next.identity.producer=0;break;
   case 15:{unsigned x;std::memcpy(&x,next.bytes.data()+96,4);++x;std::memcpy(next.bytes.data()+96,&x,4);break;}
   case 16:{for(unsigned off:{64u,96u}){unsigned x;std::memcpy(&x,next.bytes.data()+112+off,4);++x;std::memcpy(next.bytes.data()+112+off,&x,4);}break;}}
  assert(!pair.push(std::move(next)));assert(!pair.sample(108333333,mid)&&mid==owned);
 }
 // Same address/cel/resources after original reinitialization must not bridge lifetimes.
 pair.reset();assert(!pair.push(frame(a,1,100000000,1)));
 set32(c.r[4],object);set32(c.r[31],0xdeadbeef);c.budget=1000000;gen::unit_0009(c,119,0);
 assert(gen::actor_generation==2&&ld32(object+8)==0&&ld16(object+124)==65535);
 set32(c.r[4],object);set32(c.r[5],0);set32(c.r[6],0);set32(c.r[31],0xdeadbeef);gen::unit_0009(c,123,0);
 st16(object+14,224);st32(object+16,100);
 auto reused=frame(render(322),2,116666666,2);reused.identity.actor_generation=gen::actor_generation;
 assert(!pair.push(std::move(reused))&&!pair.sample(108333333,mid));
 std::cout<<"owned HSE source-time pair: real middle draw exact, 17 lifecycle/state refusals PASS\n";
 // No live invocation, GPU upload, resource lifetime, camera or cel-transition proof.
 std::cout<<"actual B01 cel0: 13 packets, owned midpoint equals original draw at middle X; changed state/UV/layout refused PASS\n";
}
