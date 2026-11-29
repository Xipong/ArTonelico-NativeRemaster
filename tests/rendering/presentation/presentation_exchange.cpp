#include "at1_presentation_exchange.hpp"
#include "at1_presented_history.hpp"
#include <cstdint>
#include <array>
#include <cassert>
#include <atomic>
#include <thread>
#include <algorithm>
#include <iostream>
struct Record {std::uint64_t frame{},identity{};bool acknowledged{},success{};bool operator==(const Record&)const=default;};
struct PointerRecord {std::uint64_t frame{};bool acknowledged{},success{},viewport_matches{true};};
// Exact old coordinator policy, deliberately independent of the extracted class.
struct Old {
 std::array<Record,3> slots{};std::uint64_t last{};
 bool submit(Record x){auto p=std::find_if(slots.begin(),slots.end(),[](auto s){return !s.frame;});if(p==slots.end())return false;*p=x;return true;}
 bool ack(std::uint64_t f,bool ok){if(f<=last)return false;for(auto &s:slots)if(s.frame==f){s.acknowledged=true;s.success=ok;last=f;return true;}return false;}
 auto drain(){std::array<Record,3> out{};unsigned n=0;for(auto &s:slots)if(s.acknowledged){out[n++]=s;s={};}return out;}
 void clear(){slots={};}
};
static void exchange(){
 using Exchange=ps2::at1_input::PresentationExchange<Record,3>;
 Exchange q;Old ref;std::uint32_t seed=0x7348a1;
 auto next=[&]{seed^=seed<<13;seed^=seed>>17;seed^=seed<<5;return seed;};
 for(unsigned i=0;i<100000;++i){auto op=next()%4;auto frame=next()%128;bool ok=next()&1;
  if(op==0){Record r{frame,next(),false,false};assert(q.submit(r)==ref.submit(r));}
  if(op==1)assert(q.acknowledge(frame,ok)==ref.ack(frame,ok));
  if(op==2)assert(q.drain_acknowledged()==ref.drain());
  if(op==3){q.clear_pending();ref.clear();}
  assert(q.has_acknowledged()==std::any_of(ref.slots.begin(),ref.slots.end(),
                                          [](const auto &slot){return slot.acknowledged;}));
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
 render.join();
 // Actual surface success and source-coordinate compatibility are independent.
 // A renderer refusal revokes only the latter and cannot bless a source stamp
 // which already failed the movie/mixed/ownership check on the EE thread.
 ps2::at1_input::PresentationExchange<PointerRecord,4> pointer;
 assert(pointer.submit({301,false,false,true}));
 assert(pointer.submit({302,false,false,false}));
 assert(pointer.submit({303,false,false,true}));
 assert(pointer.submit({304,false,false,true}));
 std::thread fallback_render([&]{
  assert(pointer.acknowledge(301,true,false));
  assert(pointer.acknowledge(302,true,true));
  assert(pointer.acknowledge(303,false,true));
  assert(pointer.acknowledge(304,true,true));
 });fallback_render.join();
 const auto pictures=pointer.drain_acknowledged();
 assert(pictures[0].success && !pictures[0].viewport_matches);
 assert(pictures[1].success && !pictures[1].viewport_matches);
 assert(!pictures[2].success && pictures[2].viewport_matches);
 assert(pictures[3].success && pictures[3].viewport_matches);
 assert(!pointer.acknowledge(301,true,true));
 // A GUI completion from another timeline is not equivalent, even if a
 // rewind reuses precisely the same guest frame and slot.
 pointer.reset_timeline(1);
 assert(pointer.submit({301,false,false,true}));
 std::thread stale_success([&]{assert(!pointer.acknowledge(301,true,true,0));});
 stale_success.join();
 assert(!pointer.has_acknowledged());
 assert(pointer.drain_acknowledged()[0].frame==0);
 assert(pointer.acknowledge(301,true,true,1));
 assert(pointer.has_acknowledged());
 assert(pointer.drain_acknowledged()[0].success);
 pointer.reset_timeline(2); // rollback or repeated successful load
 assert(pointer.submit({301,false,false,true}));
 assert(!pointer.acknowledge(301,false,false,1));
 assert(pointer.acknowledge(301,true,true,2));
 assert(pointer.drain_acknowledged()[0].viewport_matches);
 std::cout<<"presentation exchange: old policy, EE/render transport and independent viewport verdict PASS\n";
}

struct Image {std::uint64_t frame{},owner{},payload{};bool operator==(const Image&)const=default;};
struct OldHistory {
 std::array<Image,3> records{};unsigned next{};
 void remember(Image x){records[next]=x;next=(next+1)%records.size();}
 void clear(){records={};next=0;}
 template<class P>const Image *find(P p)const{auto i=std::find_if(records.begin(),records.end(),p);return i==records.end()?nullptr:&*i;}
};
static void history(){
 at1::input::PresentedHistory<Image,3> actual;OldHistory old;
 auto same=[&](auto predicate){auto a=actual.find(predicate),b=old.find(predicate);assert(bool(a)==bool(b));if(a)assert(*a==*b);};
 std::uint32_t seed=0x5e7831;
 auto next=[&]{seed^=seed<<13;seed^=seed>>17;seed^=seed<<5;return seed;};
 for(unsigned step=0;step<100000;++step){
  if(next()%9==0){actual.clear();old.clear();}
  else {Image i{next()%32,next()%7,step+1};actual.remember(i);old.remember(i);}
  const auto frame=next()%32,owner=next()%7;
  same([&](auto i){return i.frame&&i.frame==frame&&i.owner==owner;});
  same([&](auto i){return i.frame==frame;});same([](auto){return true;});
 }
 actual.clear();actual.remember({9,1,10});actual.remember({9,1,20});actual.remember({9,2,30});
 auto key=[](auto i){return i.frame==9&&i.owner==1;};assert(actual.find(key)->payload==10);
 actual.remember({9,1,40});assert(actual.find(key)->payload==40); // physical first, not newest policy
 actual.remember({9,1,50});assert(actual.find(key)->payload==40);
 assert(!actual.find([](auto i){return i.frame==99;}));
 actual.clear();assert(!actual.find([](auto i){return i.frame!=0;}));actual.remember({10,3,60});
 assert(actual.find([](auto){return true;})->payload==60); // reset insertion cursor
 at1::input::PresentedHistory<Image,1> single;single.remember({1,1,1});single.remember({2,2,2});assert(single.find([](auto){return true;})->payload==2);
 std::cout<<"presented history exact old physical-slot lookup/overwrite/clear policy PASS\n";
}

int main(){exchange();history();}
