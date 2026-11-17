#include "stretch.hpp"
#include <algorithm>
#include <cassert>
#include <iostream>
#include <thread>
#include <vector>
static ps2sound::SoundPipe* current;
static void overlay(std::int16_t*,std::size_t){assert(current);(void)current->rendering_adaptive();}
int main(){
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
