#include "at1_presentation_exchange.hpp"
#include <array>
#include <cassert>
#include <atomic>
#include <thread>
#include <algorithm>
#include <iostream>
struct Record {std::uint64_t frame{},identity{};bool acknowledged{},success{};bool operator==(const Record&)const=default;};
// Exact old coordinator policy, deliberately independent of the extracted class.
struct Old {
 std::array<Record,3> slots{};std::uint64_t last{};
 bool submit(Record x){auto p=std::find_if(slots.begin(),slots.end(),[](auto s){return !s.frame;});if(p==slots.end())return false;*p=x;return true;}
 bool ack(std::uint64_t f,bool ok){if(f<=last)return false;for(auto &s:slots)if(s.frame==f){s.acknowledged=true;s.success=ok;last=f;return true;}return false;}
 auto drain(){std::array<Record,3> out{};unsigned n=0;for(auto &s:slots)if(s.acknowledged){out[n++]=s;s={};}return out;}
 void clear(){slots={};}
};
int main(){
 using Exchange=ps2::at1_input::PresentationExchange<Record,3>;
 Exchange q;Old ref;std::uint32_t seed=0x7348a1;
 auto next=[&]{seed^=seed<<13;seed^=seed>>17;seed^=seed<<5;return seed;};
 for(unsigned i=0;i<100000;++i){auto op=next()%4;auto frame=next()%128;bool ok=next()&1;
  if(op==0){Record r{frame,next(),false,false};assert(q.submit(r)==ref.submit(r));}
  if(op==1)assert(q.acknowledge(frame,ok)==ref.ack(frame,ok));
  if(op==2)assert(q.drain_acknowledged()==ref.drain());
  if(op==3){q.clear_pending();ref.clear();}
 }
 assert(q.drain_acknowledged()==ref.drain());
 Exchange flow;assert(flow.submit({10,1}));assert(flow.submit({11,2}));assert(flow.submit({12,3}));assert(!flow.submit({13,4}));
 assert(!flow.acknowledge(99,true));assert(flow.acknowledge(11,false));assert(!flow.acknowledge(10,true));
 auto a=flow.drain_acknowledged();assert(a[0]==(Record{11,2,true,false})&&a[1].frame==0);
 assert(flow.submit({13,4}));assert(flow.acknowledge(13,true));assert(!flow.acknowledge(13,true));
 flow.clear_pending();assert(!flow.acknowledge(12,true));assert(!flow.acknowledge(14,true));
 assert(flow.submit({14,5}));assert(flow.acknowledge(14,true));assert(flow.drain_acknowledged()[0].identity==5);
 // Revocation can release the transport lock before EE-only owner cleanup.
 // The renderer can only acknowledge, and sees the retired frame as unknown.
 Exchange retired;assert(retired.submit({200,9}));retired.clear_pending();
 bool owner_cleanup_done=false;
 std::thread late_render([&]{assert(!retired.acknowledge(200,true));});
 late_render.join();owner_cleanup_done=true;assert(owner_cleanup_done);
 assert(retired.drain_acknowledged()[0].frame==0);
 Exchange threaded;std::atomic<unsigned> phase{0};
 std::thread render([&]{for(unsigned i=1;i<=128;++i){while(phase.load()!=2*i-1)std::this_thread::yield();assert(threaded.acknowledge(i,i%2));phase.store(2*i);}});
 for(unsigned i=1;i<=128;++i){assert(threaded.submit({i,i+1000}));phase.store(2*i-1);while(phase.load()!=2*i)std::this_thread::yield();auto out=threaded.drain_acknowledged();assert(out[0]==(Record{i,i+1000,true,bool(i%2)}));}
 render.join();std::cout<<"presentation exchange: exact old policy differential and EE/render transport PASS\n";
}
