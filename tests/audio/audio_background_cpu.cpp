#include "stretch.hpp"
#include <algorithm>
#include <cassert>
#include <iostream>
#include <vector>
int main(){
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
