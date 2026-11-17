#include "ps2/audio_clock.hpp"
#include <cassert>
#include <limits>
#include <thread>
int main(){
 using namespace ps2::audio_clock;
 accepted(0,256,256,1);assert(!snapshot().valid);
 configure(true);const auto first=snapshot().epoch;
 accepted(0,256,256,10);accepted(1,512,512,11);
 for(unsigned n=0;n<8;++n)output(12+n,32,{32,32},{224-n*32,480-n*32},n%2==0);
 auto s=snapshot();assert(s.valid&&s.output_frames==256&&s.sink_frames==128);
 assert(s.accepted[0]==256&&s.consumed[0]==256&&s.queued[0]==0);
 assert(s.accepted[1]==512&&s.consumed[1]==256&&s.queued[1]==256);
 discontinuity();s=snapshot();assert(s.valid&&s.epoch==first+1&&s.output_frames==0);
 discontinuity(true);assert(!snapshot().valid);discontinuity();assert(!snapshot().valid);
 configure(true);std::atomic<bool> locked{},release{};
 std::thread owner([&]{std::lock_guard lock(detail::mutex);locked=true;while(!release.load())std::this_thread::yield();});
 while(!locked.load())std::this_thread::yield();
 accepted(0,1,1,1);release=true;owner.join();assert(!snapshot().valid);
 configure(true);accepted(0,std::numeric_limits<uint64_t>::max(),0,1);accepted(0,1,0,2);assert(!snapshot().valid);
 configure(true);accepted(2,1,0,1);assert(!snapshot().valid);
 configure(false);assert(!enabled()&&!snapshot().valid);
}
