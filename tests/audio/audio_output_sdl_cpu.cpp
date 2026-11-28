#include "audio_output_device.hpp"
#include "stretch.hpp"
#include "at1_player_settings.hpp"
#include <SDL.h>
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <string>
#include <vector>
namespace ps2 {
std::uint64_t frame=0;
std::uint64_t frames_run(){return frame;}
namespace os {std::string env(const char* name){const auto* value=SDL_getenv(name);return value?value:"";}}
}
ps2sound::OutputDeviceRecovery g_audio;
ps2sound::SoundPipe *g_pipe=nullptr;
std::atomic<int> g_beep_request{0};
std::atomic<unsigned> callbacks{0},heard{0},in_callback{0},expected_frames{1024};
std::atomic<bool> expect_silence{false},stale_output{false};
const char *or_unknown(const char*p){return p?p:"?";}
void mix_beep(std::int16_t*,std::size_t);
void audio_callback(void*,Uint8*stream,int bytes){
 assert(in_callback.fetch_add(1)==0);assert(unsigned(bytes/4)==expected_frames.load());
 auto*out=reinterpret_cast<std::int16_t*>(stream);
 g_pipe->render(out,std::size_t(bytes)/4,SDL_GetTicks64()/1000.0,mix_beep);
 bool audible=false;for(int i=0;i<bytes/2;++i)audible|=out[i]!=0;
 if(expect_silence.exchange(false)&&audible)stale_output=true;
 if(audible)++heard;
 ++callbacks;assert(in_callback.fetch_sub(1)==1);
}
// INSERT_PRODUCTION_BEEP
bool delay_sdl_calls=false;
SDL_AudioDeviceID probe_open(const char* name,int capture,const SDL_AudioSpec* want,SDL_AudioSpec* have,int changes){
 if(delay_sdl_calls)SDL_Delay(12);
 return SDL_OpenAudioDevice(name,capture,want,have,changes);
}
void probe_close(SDL_AudioDeviceID id){
 if(delay_sdl_calls)SDL_Delay(12);
 SDL_CloseAudioDevice(id);
}
#define SDL_OpenAudioDevice probe_open
#define SDL_CloseAudioDevice probe_close
// INSERT_PRODUCTION_ADAPTER
#undef SDL_OpenAudioDevice
#undef SDL_CloseAudioDevice
template<class Condition> void until(Condition ready){
 const auto deadline=SDL_GetTicks64()+3000;
 while(!ready()&&SDL_GetTicks64()<deadline)SDL_Delay(1);
 assert(ready());
}
void trace_owner(bool overflow){
 SDL_setenv("SDL_AUDIODRIVER","dummy",1);
 ps2sound::SoundPipe pipe;g_pipe=&pipe;
 delay_sdl_calls=true;
 assert(start_audio_output());const auto id=g_audio.id();
 ps2::frame=42;
 for(int i=0;i<10'000;++i)recover_audio_device(); // ordinary polls must not use the trace budget
 SDL_AudioDeviceEvent event{};event.type=SDL_AUDIODEVICEREMOVED;event.timestamp=100;
 audio_device_event(event);assert(g_audio.id()==id); // inventory notification, not opened-ID removal
 event.timestamp=101;event.which=id;event.iscapture=1;
 audio_device_event(event);assert(g_audio.id()==id);
 event.timestamp=102;event.iscapture=0;
 audio_device_event(event);assert(!g_audio.id()&&in_callback==0);
 ps2::frame=43;
 event.type=SDL_AUDIODEVICEADDED;event.which=0;event.timestamp=103;
 audio_device_event(event);
 until([]{recover_audio_device();return g_audio.id()!=0;});
 if(overflow)for(int i=0;i<600;++i)audio_device_event(event);
 stop_audio_output();assert(!g_audio.id()&&in_callback==0);
 SDL_Quit();
}
int main(int argc,char** argv){
 if(argc>1){trace_owner(std::string(argv[1])=="trace-overflow");return 0;}
 SDL_setenv("SDL_VIDEODRIVER","dummy",1);
 SDL_setenv("SDL_AUDIODRIVER","at1-unavailable-audio-backend",1);
 // Exercise the same SDL subsystem request as open_window. A backend failure
 // must leave keyboard/controller/window startup available to the player.
 assert(SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER)==0);
 assert(SDL_WasInit(SDL_INIT_AUDIO)==0);
 {
  ps2sound::SoundPipe pipe;g_pipe=&pipe;
  assert(!g_audio.start(SDL_GetTicks64(),g_audio_ops));
  assert(!g_audio.id()&&callbacks==0&&SDL_WasInit(SDL_INIT_AUDIO)==0);
  assert((SDL_WasInit(SDL_INIT_VIDEO)&SDL_INIT_VIDEO)!=0);
  SDL_setenv("SDL_AUDIODRIVER","dummy",1);
  g_audio.added(false,SDL_GetTicks64());
  until([]{recover_audio_device();return g_audio.id()!=0;});
  until([]{return callbacks.load()>0;});
  g_audio.stop(g_audio_ops);assert(in_callback==0);
 }
 for(unsigned buffer:{256u,512u,1024u,2048u})for(bool stretch:{false,true}){
  g_audio_ops.buffer_frames=std::uint16_t(buffer);expected_frames=buffer;
  ps2sound::PipeConfig config;config.stretch=stretch;ps2sound::SoundPipe pipe(config);g_pipe=&pipe;
  std::vector<std::int16_t> frames(6000*2);for(unsigned i=0;i<6000;++i){frames[2*i]=12000;frames[2*i+1]=-12000;}
  callbacks=heard=0;stale_output=false;expect_silence=true;
  assert(g_audio.start(SDL_GetTicks64(),g_audio_ops));until([]{return callbacks.load()>0;});
  assert(!stale_output);pipe.push(frames.data(),6000,SDL_GetTicks64()/1000.0);
  if(stretch)g_beep_request=3; // an in-flight notification must not survive replug
  until([]{return heard.load()>0;});
  const auto before_mute=callbacks.load();pipe.request_muted(true);
  until([&]{return callbacks.load()>=before_mute+2;});
  expect_silence=true;const auto while_muted=callbacks.load();pipe.push(frames.data(),6000,SDL_GetTicks64()/1000.0);
  until([&]{return callbacks.load()>while_muted;});assert(!stale_output);
  const auto audible_before_focus=heard.load();pipe.request_muted(false);
  until([&]{return heard.load()>audible_before_focus;});
  const auto original=g_audio.id();
  SDL_AudioDeviceEvent event{};event.type=SDL_AUDIODEVICEREMOVED;event.which=original;event.iscapture=1;
  audio_device_event(event);assert(g_audio.id()==original);
  event.iscapture=0;event.which=0;audio_device_event(event);assert(g_audio.id()==original);
  event.which=original;audio_device_event(event);assert(!g_audio.id()&&in_callback==0);
  const auto stopped=callbacks.load();SDL_Delay(30);assert(callbacks==stopped);
  pipe.push(frames.data(),6000,SDL_GetTicks64()/1000.0);const auto accepted=pipe.stats().pushed;
  expect_silence=true;event.type=SDL_AUDIODEVICEADDED;event.which=0;audio_device_event(event);
  until([]{recover_audio_device();return g_audio.id()!=0;});until([&]{return callbacks.load()>stopped;});
  assert(!stale_output&&pipe.stats().pushed==accepted); // drop stale output, not source counters
  const auto was_heard=heard.load();pipe.push(frames.data(),6000,SDL_GetTicks64()/1000.0);
  until([&]{return heard.load()>was_heard;});
  g_audio.stop(g_audio_ops);assert(in_callback==0);const auto ended=callbacks.load();
  SDL_Delay(30);recover_audio_device();assert(callbacks==ended&&!g_audio.id());
 }
 SDL_Quit();std::puts("real SDL failed-backend startup/recovery, callback close/reopen, 4 requested buffers, background mute/focus, format, silence and resumed output PASS");
}
