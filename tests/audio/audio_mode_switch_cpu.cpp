#include "stretch.hpp"
#include <algorithm>
#include <cassert>
#include <iostream>
#include <thread>
#include <vector>
#include <string_view>

static void test_background(){
 ps2sound::PipeConfig config;config.stretch=false;ps2sound::SoundPipe pipe(config);
 std::vector<std::int16_t> pcm(1024*2),out(256*2);
 for(unsigned i=0;i<1024;++i){pcm[i*2]=12000;pcm[i*2+1]=-12000;}
 pipe.device_tap.on=true;pipe.heard_tap.on=true;
 pipe.push(pcm.data(),1024,0);pipe.render(out.data(),256,0);assert(out[0]==12000);
 const auto before=pipe.stats();pipe.request_muted(true);pipe.render(out.data(),256,.01);
 assert(out[0]>0&&out[0]<12000);for(unsigned i=0;i<256;++i)assert(out[i*2]==-out[i*2+1]);
 for(unsigned i=239*2;i<out.size();++i)assert(out[i]==0);
 assert(pipe.stats().consumed==before.consumed+256&&pipe.stats().played==before.played+256);
 pipe.render(out.data(),256,.02);for(auto v:out)assert(v==0);assert(pipe.tempo()==1);
 pipe.render(out.data(),256,.03);for(auto v:out)assert(v==0);assert(pipe.stats().consumed==1024);
 // Muted samples were consumed, never buffered for a replay on focus return.
 for(auto &v:pcm)v=v>0?24000:-24000;
 pipe.push(pcm.data(),1024,.04);pipe.request_muted(false);pipe.render(out.data(),256,.04);
 assert(out[0]>0&&out[0]<24000);for(unsigned i=239*2;i<out.size();i+=2){assert(out[i]==24000&&out[i+1]==-24000);}
 pipe.render(out.data(),256,.05);for(unsigned i=0;i<out.size();i+=2){assert(out[i]==24000&&out[i+1]==-24000);}
 // Same output gate survives format-policy changes and a disconnected output.
 pipe.request_muted(true);pipe.render(out.data(),256,.06);pipe.request_adaptive(true);
 pipe.device_discontinuity();pipe.render(out.data(),256,.07);for(auto v:out)assert(v==0);
 pipe.request_adaptive(false);pipe.render(out.data(),256,.08);pipe.push(pcm.data(),256,.09);
 pipe.render(out.data(),256,.09);for(auto v:out)assert(v==0);
 std::vector<std::int16_t> device,heard;pipe.device_tap.take(device);pipe.heard_tap.take(heard);
 assert(std::count(device.begin(),device.end(),std::int16_t(12000))>std::count(heard.begin(),heard.end(),std::int16_t(12000)));
 std::cout<<"background output ramp: stereo phase, source drain, fresh focus resume, mode/replug gate and tap separation PASS\n";
}

static ps2sound::SoundPipe* current;
static void overlay(std::int16_t*,std::size_t){assert(current);(void)current->rendering_adaptive();}
static void test_mode_switch(){
 ps2sound::PipeConfig config;config.restart_ms=0;ps2sound::SoundPipe pipe(config);current=&pipe;
 std::vector<std::int16_t> input(4096*2),out(256*2,999);
 for(unsigned i=0;i<4096;++i){input[i*2]=std::int16_t(i%251*97);input[i*2+1]=-input[i*2];}
 assert(pipe.adaptive_requested());pipe.push(input.data(),4096,0);pipe.render(out.data(),256,0,overlay);
 const auto before=pipe.stats();pipe.request_adaptive(false);assert(!pipe.adaptive_requested());
 // Old adaptive queued samples and fade tail cannot enter the first direct block.
 pipe.render(out.data(),256,.01,overlay);assert(!pipe.rendering_adaptive());
 assert(std::all_of(out.begin(),out.end(),[](auto v){return v==0;}));
 assert(pipe.stats().pushed==before.pushed&&pipe.tempo()==1);
 pipe.push(input.data(),256,.02);pipe.request_adaptive(false); // same mode must not flush
 pipe.render(out.data(),256,.02,overlay);assert(std::equal(out.begin(),out.end(),input.begin()));
 pipe.push(input.data(),256,.03);pipe.request_adaptive(true);pipe.render(out.data(),256,.03,overlay);
 assert(pipe.rendering_adaptive());assert(std::all_of(out.begin(),out.end(),[](auto v){return v==0;}));
 pipe.push(input.data(),4096,.04);pipe.render(out.data(),256,.04,overlay);
 assert(std::any_of(out.begin(),out.end(),[](auto v){return v!=0;}));
 // GUI requests may race callbacks, but only callback changes consumer state.
 std::thread requests([&]{for(unsigned i=0;i<10000;++i)pipe.request_adaptive(i%2);pipe.request_adaptive(false);});
 for(unsigned i=0;i<1000;++i)pipe.render(out.data(),256,.05+i*.005,overlay);
 requests.join();pipe.render(out.data(),256,6,overlay);assert(!pipe.rendering_adaptive());
 pipe.push(input.data(),256,6.01);pipe.render(out.data(),256,6.01,overlay);assert(std::equal(out.begin(),out.end(),input.begin()));
 std::cout<<"callback-boundary mode changes: discard stale PCM, exact direct resume, same-mode no flush, concurrent requests PASS\n";
}

int main(int argc,char **argv){
 assert(argc==2);const std::string_view lane=argv[1];
 if(lane=="background")test_background();
 else {assert(lane=="mode-switch");test_mode_switch();}
}
