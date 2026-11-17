#include "at1_model_transport.hpp"
#include "gs/queue.hpp"
#include <cassert>
#include <cstring>
#include <thread>
#include <atomic>
#include <vector>
using namespace at1::model_transport;
Scope scope(){return {0,7,0x1300000,2,0x1310000,0x1400000};}
std::array<Tag,2> chain{{{0x1400000,{0x10000001,0,0,0}},{0x1400020,{0x70000000,0,0,0}}}};
const Snapshot& captured(){static const Snapshot value=[] {std::vector<std::uint8_t> ram(32u<<20);for(const auto&t:chain)std::memcpy(ram.data()+t.address,t.words.data(),16);Snapshot result;assert(result.capture(ram,0x1400000));return result;}();return value;}
void payload(Sender&s){std::array<std::uint8_t,16> bytes{};assert(!s.payload(0x1400010,bytes));}
Marker begin(Sender& s){assert(s.prepare(scope(),captured(),true));auto m=s.start(0x1400000,0x145,false);assert(m);return *m;}
void draw(Receiver&r){r.packet(1);r.primitive(3);}
void complete(Sender&s){assert(!s.tag(chain[0]));payload(s);assert(!s.tag(chain[1]));}
int main(){
 {Sender s;Receiver r;auto b=begin(s);r.marker(b,0);assert(!s.tag(chain[0])); // paused DMA: no end, no receipt
  draw(r);assert(s.running()&&!r.receipt());payload(s);assert(!s.tag(chain[1]));r.marker(*s.finish(),0);assert(r.receipt()&&r.receipt()->vertices==3);}
 {Sender s;Receiver r;r.marker(begin(s),0);auto foreign=chain[0];foreign.words[1]=0x12340;r.marker(*s.tag(foreign),0);draw(r);assert(!s.finish());assert(!r.receipt());}
 {Sender s;Receiver r;r.marker(begin(s),1);complete(s);draw(r);r.marker(*s.finish(),0);assert(!r.receipt());} // carryover
 {Sender s;Receiver r;r.marker(begin(s),0);complete(s);r.packet(3);r.primitive(3);draw(r);r.marker(*s.finish(),0);assert(!r.receipt());}
 {Sender s;Receiver r;r.marker(begin(s),0);assert(!s.tag(chain[0]));r.marker(*s.finish(),0);assert(!r.receipt());} // incomplete chain
 {Sender s;Receiver r;r.marker(begin(s),0);complete(s);draw(r);r.reset();r.marker(*s.finish(),0);assert(!r.receipt());}
 {Sender s;Receiver r;auto b=begin(s);r.marker(b,0);r.marker(b,0);complete(s);draw(r);r.marker(*s.finish(),0);assert(!r.receipt());}
 {Sender s;Receiver r;r.marker(begin(s),0);complete(s);r.packet(1);for(unsigned i=0;i<max_vertices;i++)r.primitive(3);r.marker(*s.finish(),0);assert(!r.receipt());}
 {Sender s;assert(!s.prepare(scope(),captured(),false));assert(s.prepare(scope(),captured(),true));assert(!s.start(0x1400010,0x145,false));assert(!s.pending());}
 {Sender s;assert(s.prepare(scope(),captured(),true));assert(!s.start(0x1400000,0x145,true));assert(!s.pending());}
 {Sender s;auto b=begin(s);auto c=s.start(0x1400000,0x145,false);assert(c&&c->kind==Kind::cancel);assert(!s.pending());}
 {Sender s;Receiver r;auto b=begin(s);complete(s);auto e=*s.finish();r.marker(b,0);draw(r);r.marker(e,0);assert(r.receipt());r.marker(b,0);draw(r);r.marker(e,0);assert(!r.receipt());}
 {Sender s;Receiver r;auto b=begin(s);complete(s);r.present(7);r.marker(b,0);draw(r);r.marker(*s.finish(),0);assert(!r.receipt());}
 {Sender s;Receiver r;r.marker(begin(s),0);complete(s);draw(r);r.present(7);r.marker(*s.finish(),0);assert(!r.receipt());}
 {Sender s;Receiver r;r.marker(begin(s),0);complete(s);draw(r);r.marker(*s.finish(),1);assert(!r.receipt());}
 {Sender s;Receiver r;r.marker(begin(s),0);complete(s);r.packet(3);draw(r);r.marker(*s.finish(),0);assert(!r.receipt());}
 // Render state/vblank boundaries use this conservative invalidation contract.
 for(auto boundary:{ps2::gs::queue::kState,ps2::gs::queue::kVblank}) {
  Sender s;Receiver r;r.marker(begin(s),0);complete(s);draw(r);
  switch(boundary){case ps2::gs::queue::kState:case ps2::gs::queue::kVblank:r.poison();break;default:assert(false);}
  draw(r);r.marker(*s.finish(),0);assert(!r.receipt());
 }
 // Actual production Ring FIFO with separate producer/consumer. The modeled
 // VU idle handler emits deferred vertices BEFORE forwarding the end marker.
 // This tests the transport contract, not actual VIF/GIF execution.
 for(bool defer:{false,true}){
  ps2::gs::queue::Ring q;q.start(4096);Sender s;auto b=begin(s);complete(s);auto e=*s.finish();std::atomic<bool> ok=false;
  std::thread consumer([&]{Receiver r;bool pending=false;unsigned n=0;while(n<4){ps2::gs::queue::Header h;const std::uint8_t*p;if(!q.peek(h,p)){std::this_thread::yield();continue;}
   if(h.type==ps2::gs::queue::kModelOwnership){Marker m{};assert(h.bytes==sizeof m);std::memcpy(&m,p,sizeof m);r.marker(m,0);}
   else if(h.type==ps2::gs::queue::kVif1){if(defer)pending=true;else draw(r);}
   else if(h.type==ps2::gs::queue::kPath3Idle){if(pending)draw(r);pending=false;}
   q.pop(h);++n;
  }ok=r.receipt().has_value()&&r.receipt()->vertices==3;});
  q.post(ps2::gs::queue::kModelOwnership,0,0,&b,sizeof b);q.post(ps2::gs::queue::kVif1,0,0,nullptr,0);q.post(ps2::gs::queue::kPath3Idle,0,0,nullptr,0);q.post(ps2::gs::queue::kModelOwnership,0,0,&e,sizeof e);consumer.join();assert(ok);
 }
}
