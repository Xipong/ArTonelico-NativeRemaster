#include "audio_output_label.hpp"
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
std::atomic<unsigned> callbacks{0},heard{0};
std::string real_name,unicode_name="Наушники \"USB\"\\音楽";
enum class Listing { Real, Missing, Duplicate, Unavailable, Mixed, Opaque, ChangedDuringOpen, Menu } listing=Listing::Real;
std::vector<std::string> menu_names;
unsigned enumeration_calls=0,open_calls=0,close_calls=0;bool opened_default=false;std::string opened_name;
SDL_AudioCallback owner_callback;
void observe_callback(void *userdata,Uint8*stream,int bytes){
 owner_callback(userdata,stream,bytes);
 auto*out=reinterpret_cast<std::int16_t*>(stream);
 if(std::any_of(out,out+bytes/2,[](auto sample){return sample!=0;}))++heard;
 ++callbacks;
}
int listed_count(int capture){assert(!capture);++enumeration_calls;
 if(listing==Listing::Unavailable)return -1;
 if(listing==Listing::Menu)return int(menu_names.size());
 if(listing==Listing::Missing)return 0;
 if(listing==Listing::Duplicate)return 3;
 if(listing==Listing::Opaque)return 2;
 if(listing==Listing::ChangedDuringOpen)return enumeration_calls==1?1:2;
 if(listing==Listing::Mixed)return 5;
 return SDL_GetNumAudioDevices(0);
}
const char* listed_name(int index,int capture){assert(!capture);
 if(listing==Listing::Menu)return menu_names.at(index).c_str();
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
 SDL_AudioSpec observed=*want;owner_callback=want->callback;observed.callback=observe_callback;
 return SDL_OpenAudioDevice(listing==Listing::Mixed&&name&&unicode_name==name?real_name.c_str():name,capture,&observed,have,changes);
}
void closed(SDL_AudioDeviceID id){++close_calls;SDL_CloseAudioDevice(id);}
#define SDL_GetNumAudioDevices listed_count
#define SDL_GetAudioDeviceName listed_name
#define SDL_OpenAudioDevice opened
#define SDL_CloseAudioDevice closed
#include "sdl_audio_host.hpp"
#undef SDL_GetNumAudioDevices
#undef SDL_GetAudioDeviceName
#undef SDL_OpenAudioDevice
#undef SDL_CloseAudioDevice
void reset(Listing next){listing=next;enumeration_calls=open_calls=close_calls=0;opened_default=false;opened_name.clear();callbacks=0;}
template<class Condition>void until(Condition ready){const auto end=SDL_GetTicks64()+3000;while(!ready()&&SDL_GetTicks64()<end)SDL_Delay(1);assert(ready());}
void check_settings_choices() {
    reset(Listing::Menu);
    menu_names={"Наушники 音楽", "長い名前", "Another very long audio output name over thirty bytes", "same", "same"};
    host_settings::Video video;
    std::string note;
    const std::vector<std::string> ordered{menu_names[2],menu_names[0],menu_names[1]};
    for (unsigned i=0; i<ordered.size(); ++i) {
        assert(select_audio_output(video,1,note) && video.audio_device==ordered[i]);
        const auto label=audio_output_label(video.audio_device);
        assert(label.index==i+1 && label.count==3 && !label.name.back());
        if(i==1)assert(std::u32string_view(label.name.data())==U"Наушники 音楽");
    }
    assert(select_audio_output(video,1,note) && video.audio_device.empty());
    assert(select_audio_output(video,-1,note) && video.audio_device==ordered.back());
    menu_names={"Headphones","New device"};
    SDL_AudioDeviceEvent changed{}; changed.type=SDL_AUDIODEVICEADDED;
    audio_device_event(changed);
    const auto missing=audio_output_label("Наушники 音楽");
    assert(missing.index==0 && missing.count==2 && std::u32string_view(missing.name.data())==U"Наушники 音楽");
    const auto long_name=ps2sound::output_choice_label({},std::string("\xFF")+"音🎧\n"+std::string(50,'x'));
    assert(std::u32string_view(long_name.name.data()).starts_with(U"?音🎧?") &&
           std::u32string_view(long_name.name.data()).size()==30);
    video.audio_device="New device";
    assert(select_audio_output(video,-1,note) && video.audio_device=="Headphones");
    assert(select_audio_output(video,1,note) && video.audio_device=="New device");
    listing=Listing::Unavailable;
    assert(select_audio_output(video,1,note) && video.audio_device.empty());
    assert(note=="Names unavailable: default only");
}
// The standalone launcher owns INI validation. Its exact device identities
// must agree with the shared SDL host, including multibyte length boundaries.
void check_output_requests() {
    const auto exact=std::string(1020,'x')+"🎧";
    const std::vector<std::string> requests{
        "",unicode_name,"音🎧",exact,exact+"x"," USB","USB ","A\tB",std::string("a\0b",3),
        "\x7f","\xff","\xe0\x80\x80","\xed\xa0\x80","\xf4\x8f\xbf\xbf","\xf4\x90\x80\x80","\xf0\x9f"
    };
    for(const auto& name:requests) {
        bool accepted=true;
        try {at1_player_settings::valid_audio_device(name);}
        catch(const std::runtime_error&) {accepted=false;}
        assert(ps2sound::valid_output_request(name)==accepted);
    }
}
int main(){
 check_output_requests();
 SDL_setenv("SDL_AUDIODRIVER","dummy",1);assert(SDL_Init(SDL_INIT_AUDIO)==0);
 check_settings_choices();
 assert(SDL_GetNumAudioDevices(0)>0);real_name=SDL_GetAudioDeviceName(0,0);
 ps2sound::PipeConfig cfg;cfg.stretch=false;ps2sound::SoundPipe pipe(cfg);g_pipe=&pipe;
 for(const auto policy:{Listing::Missing,Listing::Duplicate,Listing::Unavailable,Listing::Opaque}){
  reset(policy);g_audio_ops.requested_name=real_name;assert(!start_audio_output());assert(open_calls==0&&!g_audio.id());stop_audio_output();
 }
 for(const auto& name:{std::string("bad\nname"),std::string("bad\0name",8),std::string("\xff",1),std::string(" ")+real_name}){
  reset(Listing::Real);g_audio_ops.requested_name=name;assert(!start_audio_output());assert(!open_calls && !enumeration_calls && !g_audio.retry_due(UINT64_MAX));stop_audio_output();
 }
 // A backend without enumeration still supports the explicit default request.
 reset(Listing::Unavailable);g_audio_ops.requested_name.clear();assert(start_audio_output());
 assert(opened_default&&enumeration_calls==0);until([]{return callbacks.load()>0;});stop_audio_output();
 // Ambiguity appearing during open closes the still-paused device, no PCM consumed.
 reset(Listing::ChangedDuringOpen);g_audio_ops.requested_name=real_name;
 assert(!start_audio_output());assert(open_calls==1&&close_calls==1&&!opened_default&&!callbacks);stop_audio_output();
 // Invalid names from unrelated endpoints must not silence an existing
 // selection or poison the inventory. Only the test SDL boundary maps the
 // exact Unicode selection to the installed dummy backend's real output.
 reset(Listing::Mixed);g_audio_ops.requested_name=unicode_name;
 std::ostringstream inventory;const auto before=open_calls;assert(list_audio_outputs(inventory)==0);
 assert(open_calls==before&&SDL_WasInit(SDL_INIT_AUDIO));
 assert(start_audio_output());assert(opened_name==unicode_name&&!opened_default);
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
 queue_audio(pcm.data(),4096);
 until([]{return heard.load()>0;});
 stop_audio_output();
 SDL_Quit();assert(!SDL_WasInit(SDL_INIT_AUDIO));
 std::ostringstream standalone;assert(list_audio_outputs(standalone)==0);assert(!SDL_WasInit(SDL_INIT_AUDIO));
 std::cout<<inventory.str();
 std::fputs("named output mixed inventory/Unicode/default/absence/duplicates/open-race/hotplug PASS\n",stderr);
}
