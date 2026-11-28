"""Exercise the actual native settings selector without SDL or a display."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def test_native_unicode_audio_choices():
    window = (ROOT / 'upstream/runtime/host/window.cpp').read_text()
    start = window.index('bool enumerate_audio_choices(std::vector<std::string>& names) {')
    selector = window[start:window.index('\nvoid note_audio()', start)]
    code = r'''
#include "audio_output_device.hpp"
#include <cassert>
namespace host_settings {struct Video {std::string audio_device;bool audio_device_known=false;};}
struct AudioOutputOps {
 static inline bool available=true;
 static inline int calls=0;
 static inline std::vector<std::string> names{"Наушники 音楽","長い名前","Another very long audio output name over thirty bytes","same","same"};
 static bool enumerate(std::vector<std::string>& out){++calls;out=names;return available;}
 template<class Call> bool trace_call(const char*,Call call){return call();}
} g_audio_ops;
ps2sound::OutputChoiceCache g_audio_choices;
std::uint64_t now=0;
std::uint64_t SDL_GetTicks64(){return now;}
''' + selector + r'''
int main(){
 const auto choices=ps2sound::output_choices(AudioOutputOps::names);
 assert(choices.size()==4 && choices.front().empty());
 host_settings::Video v;std::string note;
 for(std::size_t i=1;i<choices.size();++i){
   assert(select_audio_output(v,1,note));
   assert(v.audio_device_known && v.audio_device==choices[i]);
   auto label=ps2sound::output_choice_label(choices,v.audio_device);
   assert(label.starts_with("#"+std::to_string(i)+"/3: "));
   assert(label.size()<=30);
   for(unsigned char c:label)assert(c>=32 && c<127);
 }
 assert(select_audio_output(v,1,note)&&v.audio_device.empty());
 assert(select_audio_output(v,-1,note)&&v.audio_device==choices.back());
 auto a=ps2sound::output_choice_label(choices,"Наушники 音楽");
 auto b=ps2sound::output_choice_label(choices,"長い名前");
 assert(a!=b);
 assert(a.find("Naushniki ??")!=std::string::npos);
 assert(ps2sound::output_choice_label({"","Ёжик Щука"},"Ёжик Щука")=="#1/1: Yozhik Shchuka");
 // Actual display path caches enumeration across settings frames.
 g_audio_choices.invalidate();
 const auto prior=AudioOutputOps::calls;
 assert(audio_output_label("Наушники 音楽")==a);
 for(int i=0;i<300;++i)assert(audio_output_label("Наушники 音楽")==a);
 assert(AudioOutputOps::calls==prior+1);
 now=999;audio_output_label("Наушники 音楽");assert(AudioOutputOps::calls==prior+1);
 now=1000;audio_output_label("Наушники 音楽");assert(AudioOutputOps::calls==prior+2);
 g_audio_choices.invalidate();audio_output_label("Наушники 音楽");assert(AudioOutputOps::calls==prior+3);
 assert(ps2sound::output_choice_label(choices,"gone").starts_with("Missing: "));
 v.audio_device="missing";select_audio_output(v,1,note);assert(v.audio_device.empty());
 AudioOutputOps::available=false;select_audio_output(v,1,note);assert(v.audio_device.empty());
 assert(note=="Names unavailable: default only");
 auto calls=AudioOutputOps::calls;
 AudioOutputOps::available=true;
 audio_output_label("Наушники 音楽");assert(AudioOutputOps::calls==calls);
 now+=1000;assert(audio_output_label("Наушники 音楽")==a);
 assert(AudioOutputOps::calls==calls+1);
 assert(ps2sound::output_choices({"","x","x","Русский"}).size()==2);
}
'''
    with tempfile.TemporaryDirectory() as folder:
        src=Path(folder)/'choices.cpp';src.write_text(code)
        exe=Path(folder)/'choices'
        subprocess.run(['g++','-std=c++20','-Wall','-Wextra','-Werror','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(ROOT/'upstream/runtime/host'),str(src),'-o',str(exe)],check=True)
        subprocess.run([str(exe)],check=True)
    assert 'audio_output_label(video.audio_device)' in window
    assert 'Device name is shortened' not in window

    assert 'if(!e.iscapture)g_audio_choices.invalidate();' in window
