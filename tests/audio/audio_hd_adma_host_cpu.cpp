// Actual production ADMA/mixer TU with bounded kernel event observers.
// SDL dummy callback below is real; this is not a whole-game/kernel run.
#include "iop/spu2.hpp"
#include "iop/iop.hpp"
#include "iop/kernel.hpp"
#include "ps2/audio_clock.hpp"
#include <cstring>
#include <utility>
#include <stdexcept>
#include "sdl_audio_host.hpp"

namespace fixture {
std::uint64_t clock{}, next{};
ps2::iop::kernel::JobHandler handler{};
std::vector<unsigned> completed;
std::vector<std::pair<unsigned, std::uint32_t>> progress;
void advance() {
    clock = next;
    handler(ps2::iop::kernel::Job{ps2::iop::kernel::kJobSpuTick});
}
}
namespace ps2::iop {
std::uint8_t g_ram[kRamSize + 16] = {};
void bad_span(const char *what, std::uint32_t address, std::uint64_t size, const char *action) {
    if(std::strcmp(what,"ADMA sound input")||address!=kRamSize-512||size!=1024||std::strcmp(action,"read round to the start"))
        throw std::runtime_error("unexpected ADMA span");
}
}
namespace ps2::iop::hw {
void dma_progress(unsigned channel, std::uint32_t madr) { fixture::progress.emplace_back(channel, madr); }
void raise_interrupt(unsigned) {}
}
namespace ps2::iop::kernel {
std::uint64_t now() { return fixture::clock; }
void register_job(std::uint32_t kind, JobHandler handler) {
    if (kind == kJobSpuTick) fixture::handler = handler;
}
void schedule(std::uint64_t at, const Job &job) {
    if (job.kind == kJobDmaDone) fixture::completed.push_back(job.a);
    if (job.kind == kJobSpuTick) fixture::next = at;
}
}

#include "stretch.hpp"
#include "ps2/native_lossless_music.hpp"
#include <SDL.h>
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstring>
#include <utility>
#include <iostream>
#include <filesystem>
#include <fstream>
#include <string_view>
#include <vector>
std::vector<std::int16_t> captured;
std::atomic<std::size_t> written{0};
std::atomic<bool> overflow{false};
void observe(void*userdata,Uint8*stream,int length){
 audio_callback(userdata,stream,length);
 auto count=std::size_t(length)/2;auto at=written.load(std::memory_order_relaxed);
 if(at>captured.size()||count>captured.size()-at){overflow=true;return;}
 std::memcpy(captured.data()+at,stream,count*2);written.store(at+count,std::memory_order_release);
}
#ifdef _WIN32
int wmain(int argc,wchar_t**argv){
 assert(argc==4);const std::wstring_view lane=argv[3];
 const bool adma=lane==L"adma";
 assert(adma||lane==L"direct");
#else
int main(int argc,char**argv){
 assert(argc==4);const std::string_view lane=argv[3];
 const bool adma=lane=="adma";
 assert(adma||lane=="direct");
#endif
 SDL_setenv("SDL_AUDIODRIVER","dummy",1);assert(SDL_Init(SDL_INIT_AUDIO)==0);
 using namespace ps2::iop::native_music;LosslessMusicCatalog catalog;assert(catalog.add({0,5},argv[1]));
 const auto d=catalog.describe({0,5});assert(d&&d->frame_count==2304&&d->sample_rate==48000);
 std::ifstream expected_file(std::filesystem::path(argv[2]),std::ios::binary);std::vector<std::int16_t> expected(2304*2);expected_file.read((char*)expected.data(),expected.size()*2);assert(std::size_t(expected_file.gcount())==expected.size()*2);
 for(unsigned core=0;core<(adma?2u:1u);++core)for(unsigned buffer:{256u,1024u})for(unsigned mode=0;mode<4;++mode){
  ps2sound::PipeConfig config;config.stretch=false;ps2sound::SoundPipe pipe(config);g_pipe=&pipe;
  std::vector<std::int16_t> left(2304,321),right(2304,-123),interleaved(4608);
  if(mode==3){assert(!catalog.replace({0,999},0,left,right));for(unsigned i=0;i<2304;++i)assert(left[i]==321&&right[i]==-123);}
  else assert(catalog.replace({0,5},0,left,right));
  for(unsigned i=0;i<2304;++i){interleaved[2*i]=left[i];interleaved[2*i+1]=right[i];}
  if(mode!=3)assert(interleaved==expected);
  unsigned frames=2304;
  if(adma){
   namespace spu=ps2::iop::spu2;
   fixture::clock=fixture::next=0;fixture::completed.clear();fixture::progress.clear();
   ps2::audio_clock::configure(true);spu::reset();
   spu::set_sink(queue_audio);
   spu::write(core*0x400+0x1b0,1u<<core,2);spu::write(0x760+core*0x28,0x8000,2);spu::write(0x762+core*0x28,0x8000,2);
   spu::write(0x76c+core*0x28,0x7fff,2);spu::write(0x76e + core*0x28,0x8000,2);
   const unsigned address=core?ps2::iop::kRamSize-512:0x10000;
   for(unsigned i=0;i<2304;++i){unsigned group=i/256,at=i%256;std::memcpy(ps2::iop::ram_ptr(address+group*1024+at*2),&interleaved[2*i],2);std::memcpy(ps2::iop::ram_ptr(address+group*1024+512+at*2),&interleaved[2*i+1],2);}
   spu::dma(core,address,2304,true,core?7:4);
   // The first 32-frame tick precedes the next 256-frame ADMA half by 224 frames.
   constexpr unsigned pad=224;
   frames=2304+pad;
   assert(frames%32==0);
   for(unsigned n=0;n<frames/32;++n)fixture::advance();
   assert(fixture::completed == std::vector<unsigned>{core ? 7u : 4u});
   assert(fixture::progress.size()==9);
   for (unsigned piece=0;piece<9;++piece)
       assert((fixture::progress[piece]==std::pair{core ? 7u : 4u, address+(piece+1)*1024}));
   const auto clock=ps2::audio_clock::snapshot();
   assert(clock.valid && clock.iop_cycles==fixture::clock);
   assert(clock.output_frames==frames && clock.sink_frames==frames);
   assert(clock.accepted[core]==2304 && clock.padding[core]==pad);
   assert(clock.consumed[core]==frames && !clock.queued[core] && !clock.discarded[core]);
   assert(!clock.accepted[1-core] && !clock.padding[1-core] && !clock.consumed[1-core]);
   // Independently reconstruct signed input/master fixed-point gains.
   auto scale=[](int value,int gain){const std::int64_t product=std::int64_t(value)*gain;return int(product>=0?product/32768:-((-product+32767)/32768));};
   for(unsigned i=0;i<2304;++i){interleaved[2*i]=std::int16_t(scale(scale(interleaved[2*i],32767),32767));interleaved[2*i+1]=std::int16_t(scale(scale(interleaved[2*i+1],-32768),32767));}
   interleaved.insert(interleaved.begin(),pad*2,0);
  }else{
   // Supplied handoff, not an assertion that guest mixer/DMA has been executed.
   for(unsigned i=0;i<2304;i+=32)queue_audio(interleaved.data()+i*2,32);
  }

  if(mode==1)pipe.request_muted(true);
  if(mode==2)pipe.device_discontinuity();
  captured.assign(32768,777);written=0;overflow=false;
  SDL_AudioSpec want{},have{};want.freq=48000;want.format=AUDIO_S16SYS;want.channels=2;want.samples=Uint16(buffer);want.callback=observe;
  auto device=SDL_OpenAudioDevice(nullptr,0,&want,&have,0);assert(device&&have.freq==48000&&have.channels==2&&have.format==AUDIO_S16SYS&&have.samples==buffer);
  SDL_PauseAudioDevice(device,0);auto deadline=SDL_GetTicks64()+2000;
  while(written.load(std::memory_order_acquire)<interleaved.size()+buffer*2&&SDL_GetTicks64()<deadline)SDL_Delay(1);
  SDL_CloseAudioDevice(device);assert(!overflow&&written>=interleaved.size()+buffer*2);
  for(std::size_t i=0;i<written;++i){int sample=(mode==2||i>=interleaved.size())?0:interleaved[i];if(mode==1){const int gain=std::max(0,239-int(i/2));const int value=sample*gain;sample=(value+(value>=0?120:-120))/240;}if(captured[i]!=sample){std::cerr<<"mode="<<mode<<" buffer="<<buffer<<" i="<<i<<" got="<<captured[i]<<" expected="<<sample<<" pushed="<<pipe.stats().pushed<<" dropped="<<pipe.stats().dropped<<"\n";std::abort();}}
 }
 SDL_Quit();std::cout<<(adma?"HD PCM through actual ADMA/mixer and host callbacks":"HD PCM to actual host callbacks")<<": direct exact stereo, mute drain, discontinuity and supplied fallback PASS\n";
 return 0;
}
