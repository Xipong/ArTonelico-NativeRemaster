#include "audio_output_device.hpp"
#include "stretch.hpp"
#include "at1_player_settings.hpp"
#include <SDL.h>
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstdio>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>
namespace ps2 {
std::uint64_t frames_run(){return 0;}
namespace os {std::string env(const char* name){const auto* value=SDL_getenv(name);return value?value:"";}}
}
ps2sound::OutputDeviceRecovery g_audio;
ps2sound::SoundPipe *g_pipe=nullptr;
std::atomic<int> g_beep_request{0};
std::atomic<unsigned> callbacks{0},heard{0};
std::string real_name,unicode_name="Наушники \"USB\"\\音楽";
enum class Listing { Real, Missing, Duplicate, Unavailable, Mixed, Opaque, ChangedDuringOpen } listing=Listing::Real;
unsigned enumeration_calls=0,open_calls=0,close_calls=0;bool opened_default=false;std::string opened_name;
const char *or_unknown(const char *p){return p?p:"?";}
void audio_callback(void*,Uint8*stream,int bytes){
 auto*out=reinterpret_cast<std::int16_t*>(stream);
 g_pipe->render(out,std::size_t(bytes)/4,SDL_GetTicks64()/1000.0);
 if(std::any_of(out,out+bytes/2,[](auto sample){return sample!=0;}))++heard;
 ++callbacks;
}
int listed_count(int capture){assert(!capture);++enumeration_calls;
 if(listing==Listing::Unavailable)return -1;
 if(listing==Listing::Missing)return 0;
 if(listing==Listing::Duplicate)return 3;
 if(listing==Listing::Opaque)return 2;
 if(listing==Listing::ChangedDuringOpen)return enumeration_calls==1?1:2;
 if(listing==Listing::Mixed)return 5;
 return SDL_GetNumAudioDevices(0);
}
const char* listed_name(int index,int capture){assert(!capture);
 if(listing==Listing::Mixed) {
  const char* names[]={"Auxiliary USB ",unicode_name.c_str(),"", "broken\nendpoint", "\xff"};
  return names[index];
 }
 if(listing==Listing::Opaque)return index==0?real_name.c_str():nullptr;
 if(listing==Listing::Duplicate)return index==1?"Auxiliary USB ":real_name.c_str();
 if(listing==Listing::ChangedDuringOpen)return real_name.c_str();
 return SDL_GetAudioDeviceName(index,0);
}
SDL_AudioDeviceID opened(const char*name,int capture,const SDL_AudioSpec*want,SDL_AudioSpec*have,int changes){
 assert(!capture);++open_calls;opened_default=!name;opened_name=name?name:"";
 return SDL_OpenAudioDevice(listing==Listing::Mixed&&name&&unicode_name==name?real_name.c_str():name,capture,want,have,changes);
}
void closed(SDL_AudioDeviceID id){++close_calls;SDL_CloseAudioDevice(id);}
#define SDL_GetNumAudioDevices listed_count
#define SDL_GetAudioDeviceName listed_name
#define SDL_OpenAudioDevice opened
#define SDL_CloseAudioDevice closed
// INSERT_PRODUCTION_ADAPTER
// INSERT_PRODUCTION_INVENTORY
#undef SDL_GetNumAudioDevices
#undef SDL_GetAudioDeviceName
#undef SDL_OpenAudioDevice
#undef SDL_CloseAudioDevice
void reset(Listing next){listing=next;enumeration_calls=open_calls=close_calls=0;opened_default=false;opened_name.clear();callbacks=0;g_audio_ops.missing_reported=false;}
template<class Condition>void until(Condition ready){const auto end=SDL_GetTicks64()+3000;while(!ready()&&SDL_GetTicks64()<end)SDL_Delay(1);assert(ready());}
int main(){
 SDL_setenv("SDL_AUDIODRIVER","dummy",1);assert(SDL_Init(SDL_INIT_AUDIO)==0);
 assert(SDL_GetNumAudioDevices(0)>0);real_name=SDL_GetAudioDeviceName(0,0);
 ps2sound::PipeConfig cfg;cfg.stretch=false;ps2sound::SoundPipe pipe(cfg);g_pipe=&pipe;
 for(const auto policy:{Listing::Missing,Listing::Duplicate,Listing::Unavailable,Listing::Opaque}){
  reset(policy);g_audio_ops.requested_name=real_name;assert(!g_audio.start(SDL_GetTicks64(),g_audio_ops));assert(open_calls==0&&!g_audio.id());g_audio.stop(g_audio_ops);
 }
 for(const auto& name:{std::string("bad\nname"),std::string("bad\0name",8),std::string("\xff",1),std::string(" ")+real_name}){
  reset(Listing::Real);g_audio_ops.requested_name=name;assert(!g_audio.start(SDL_GetTicks64(),g_audio_ops));assert(!open_calls);g_audio.stop(g_audio_ops);
 }
 // A backend without enumeration still supports the explicit default request.
 reset(Listing::Unavailable);g_audio_ops.requested_name.clear();assert(g_audio.start(SDL_GetTicks64(),g_audio_ops));
 assert(opened_default&&enumeration_calls==0);until([]{return callbacks.load()>0;});g_audio.stop(g_audio_ops);
 // Ambiguity appearing during open closes the still-paused device, no PCM consumed.
 reset(Listing::ChangedDuringOpen);g_audio_ops.requested_name=real_name;
 assert(!g_audio.start(SDL_GetTicks64(),g_audio_ops));assert(open_calls==1&&close_calls==1&&!opened_default&&!callbacks);g_audio.stop(g_audio_ops);
 // Invalid names from unrelated endpoints must not silence an existing
 // selection or poison the inventory. Only the test SDL boundary maps the
 // exact Unicode selection to the installed dummy backend's real output.
 reset(Listing::Mixed);g_audio_ops.requested_name=unicode_name;
 std::ostringstream inventory;const auto before=open_calls;assert(list_audio_outputs(inventory)==0);
 assert(open_calls==before&&SDL_WasInit(SDL_INIT_AUDIO));
 assert(g_audio.start(SDL_GetTicks64(),g_audio_ops));assert(opened_name==unicode_name&&!opened_default);
 until([]{return callbacks.load()>0;});const auto id=g_audio.id();
 SDL_AudioDeviceEvent event{};event.type=SDL_AUDIODEVICEREMOVED;event.which=id;audio_device_event(event);assert(!g_audio.id());
 listing=Listing::Missing;const auto opens_before=open_calls;
 const auto end=SDL_GetTicks64()+300;while(SDL_GetTicks64()<end){recover_audio_device();SDL_Delay(1);}
 assert(open_calls==opens_before&&!g_audio.id()); // never silently opened speakers/default
 listing=Listing::Mixed;event.type=SDL_AUDIODEVICEADDED;audio_device_event(event);
 const auto stopped=callbacks.load();
 until([]{recover_audio_device();return g_audio.id()!=0;});assert(opened_name==unicode_name&&!opened_default);
 until([&]{return callbacks.load()>stopped;}); // first callback discards stale samples
 const std::vector<std::int16_t> pcm(4096*2,12000);
 pipe.push(pcm.data(),4096,SDL_GetTicks64()/1000.0);
 until([]{return heard.load()>0;});
 g_audio.stop(g_audio_ops);
 SDL_Quit();assert(!SDL_WasInit(SDL_INIT_AUDIO));
 std::ostringstream standalone;assert(list_audio_outputs(standalone)==0);assert(!SDL_WasInit(SDL_INIT_AUDIO));
 std::cout<<inventory.str();
 std::fputs("named output mixed inventory/Unicode/default/absence/duplicates/open-race/hotplug PASS\n",stderr);
}
