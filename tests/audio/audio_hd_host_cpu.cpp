#include "stretch.hpp"
#include "native_lossless_music.hpp"
#include <SDL.h>
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstring>
#include <iostream>
#include <fstream>
#include <vector>
ps2sound::SoundPipe *g_pipe=nullptr;
namespace ps2::crash {enum class Thread{Sound};void enter_thread(Thread){}void test_poll(Thread){}}
double audio_seconds(){return SDL_GetTicks64()/1000.0;}
struct Telemetry {void add(int,int,double){}} g_pushlog;
// Direct mode intentionally excludes host notification overlays.
void mix_beep(std::int16_t*,std::size_t){assert(!g_pipe->rendering_adaptive());}
// INSERT_PRODUCTION_CALLBACKS
std::vector<std::int16_t> captured;
std::atomic<std::size_t> written{0};
std::atomic<bool> overflow{false};
void observe(void*userdata,Uint8*stream,int length){
 audio_callback(userdata,stream,length);
 auto count=std::size_t(length)/2;auto at=written.load(std::memory_order_relaxed);
 if(at>captured.size()||count>captured.size()-at){overflow=true;return;}
 std::memcpy(captured.data()+at,stream,count*2);written.store(at+count,std::memory_order_release);
}
int main(int argc,char**argv){
 assert(argc==3);SDL_setenv("SDL_AUDIODRIVER","dummy",1);assert(SDL_Init(SDL_INIT_AUDIO)==0);
 using namespace ps2::iop::native_music;LosslessMusicCatalog catalog;assert(catalog.add({0,5},argv[1]));
 const auto d=catalog.describe({0,5});assert(d&&d->frame_count==2304&&d->sample_rate==48000);
 std::ifstream expected_file(argv[2],std::ios::binary);std::vector<std::int16_t> expected(2304*2);expected_file.read((char*)expected.data(),expected.size()*2);assert(std::size_t(expected_file.gcount())==expected.size()*2);
 for(unsigned buffer:{256u,1024u})for(unsigned mode=0;mode<4;++mode){
  ps2sound::PipeConfig config;config.stretch=false;ps2sound::SoundPipe pipe(config);g_pipe=&pipe;
  std::vector<std::int16_t> left(2304,321),right(2304,-123),interleaved(4608);
  if(mode==3){assert(!catalog.replace({0,999},0,left,right));for(unsigned i=0;i<2304;++i)assert(left[i]==321&&right[i]==-123);}
  else assert(catalog.replace({0,5},0,left,right));
  for(unsigned i=0;i<2304;++i){interleaved[2*i]=left[i];interleaved[2*i+1]=right[i];}
  if(mode!=3)assert(interleaved==expected);
  // Supplied handoff, not an assertion that guest mixer/DMA has been executed.
  for(unsigned i=0;i<2304;i+=32)queue_audio(interleaved.data()+i*2,32);
  if(mode==1)pipe.request_muted(true);
  if(mode==2)pipe.device_discontinuity();
  captured.assign(32768,777);written=0;overflow=false;
  SDL_AudioSpec want{},have{};want.freq=48000;want.format=AUDIO_S16SYS;want.channels=2;want.samples=Uint16(buffer);want.callback=observe;
  auto device=SDL_OpenAudioDevice(nullptr,0,&want,&have,0);assert(device&&have.freq==48000&&have.channels==2&&have.format==AUDIO_S16SYS&&have.samples==buffer);
  SDL_PauseAudioDevice(device,0);auto deadline=SDL_GetTicks64()+2000;
  while(written.load(std::memory_order_acquire)<4608+buffer*2&&SDL_GetTicks64()<deadline)SDL_Delay(1);
  SDL_CloseAudioDevice(device);assert(!overflow&&written>=4608+buffer*2);
  for(std::size_t i=0;i<written;++i){int sample=(mode==2||i>=4608)?0:interleaved[i];if(mode==1){const int gain=std::max(0,239-int(i/2));const int value=sample*gain;sample=(value+(value>=0?120:-120))/240;}if(captured[i]!=sample){std::cerr<<"mode="<<mode<<" buffer="<<buffer<<" i="<<i<<" got="<<captured[i]<<" expected="<<sample<<" pushed="<<pipe.stats().pushed<<" dropped="<<pipe.stats().dropped<<"\n";std::abort();}}
  auto stats=pipe.stats();assert(stats.pushed==2304&&stats.stretched==0);if(mode!=2)assert(stats.played==2304);assert(pipe.tempo()==1.0);
 }
 SDL_Quit();std::cout<<"HD PCM to actual host callbacks: direct exact stereo, mute drain, discontinuity and supplied fallback PASS\n";
}
