#include "stretch.hpp"
#include <array>
#include <cassert>
#include <deque>
#include <vector>
#include <iostream>
int main(){ps2sound::PipeConfig config;config.stretch=false;ps2sound::SoundPipe pipe(config);
 std::deque<std::int16_t> expected;std::uint32_t seed=123;auto random=[&](){seed=seed*1664525u+1013904223u;return seed;};
 double now=0;std::uint64_t accepted=0,rendered=0;
 for(unsigned iteration=0;iteration<1200;++iteration){
  const auto push=expected.size()<4000?random()%700:0;std::vector<std::int16_t> in(push*2);
  for(unsigned i=0;i<push;++i){const auto value=std::int16_t(int(random()%60001)-30000);in[2*i]=value;in[2*i+1]=-value;}
  if(iteration==0&&push){in[0]=-32768;in[1]=32767;}
  if(push){pipe.push(in.data(),push,now);expected.insert(expected.end(),in.begin(),in.end());accepted+=push;}
  pipe.frame(now);const unsigned n=1+random()%1024;std::vector<std::int16_t> out(n*2,999);pipe.render(out.data(),n,now);
  for(unsigned i=0;i<n;++i){if(!expected.empty()){assert(out[2*i]==expected.front());expected.pop_front();assert(out[2*i+1]==expected.front());expected.pop_front();++rendered;}else assert(out[2*i]==0&&out[2*i+1]==0);}
  assert(pipe.tempo()==1.0);now+=double(n)/48000;
 }
 auto stats=pipe.stats();assert(stats.pushed==accepted&&stats.played==rendered&&!stats.dropped&&!stats.stretched&&stats.silence&&stats.dry);
 // A partial first block is a real interruption. Startup silence and the
 // continuing silence after that interruption do not create extra episodes.
 {
  ps2sound::SoundPipe startup(config);
  std::array<std::int16_t,8> first{};
  startup.render(first.data(),4,1.);
  assert(startup.stats().dry==0);
  startup.push(first.data(),2,1.01);
  startup.render(first.data(),4,1.02);
  const auto first_short=startup.stats();
  assert(first_short.dry==1 && first_short.last_short.requested==4 && first_short.last_short.supplied==2);
  startup.render(first.data(),4,1.03);
  assert(startup.stats().dry==1);
 }
 std::vector<std::int16_t> queued(512*2,123);pipe.push(queued.data(),512,now);pipe.flush();
 std::vector<std::int16_t> out(1024*2,999);pipe.render(out.data(),1024,now);for(auto s:out)assert(s==0);
 // Restart does not fade, stretch or leak the opposite channel.
 std::vector<std::int16_t> impulses(1024*2);for(unsigned i=0;i<1024;i+=7)impulses[2*i]=32767;
 pipe.push(impulses.data(),1024,now+0.1);pipe.render(out.data(),1024,now+0.1);assert(out==impulses);
 assert(pipe.stats().stretched==0);
 // Keep underrun observations from the short callback, even after a later full one.
 pipe.request_muted(true);
 pipe.push(queued.data(),512,now+0.19);
 pipe.render(out.data(),1024,now+0.20);
 const auto shortage=pipe.stats();
 assert(shortage.last_short.requested==1024 && shortage.last_short.supplied==512);
 assert(shortage.last_short.time==now+0.20 && shortage.last_short.last_push==now+0.19);
 assert(shortage.last_short.callback_gap>0.099 && shortage.last_short.callback_gap<0.101);
 assert(shortage.last_short.queued_ms==512.0/48 && shortage.last_short.muted);
 pipe.push(impulses.data(),1024,now+0.21);
 pipe.render(out.data(),1024,now+0.22);
 assert(pipe.stats().dry==shortage.dry && pipe.stats().last_short.time==shortage.last_short.time);
 std::cout<<"direct SoundPipe:1200 variable callbacks exact stereo, underrun zeros, flush/restart, no crossfeed PASS\n";
}
