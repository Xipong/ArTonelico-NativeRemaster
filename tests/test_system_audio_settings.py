from pathlib import Path
import subprocess,tempfile,unittest
ROOT=Path(__file__).resolve().parents[1]
class SystemAudio(unittest.TestCase):
 def test_real_host_route_transaction(self):
  source=(ROOT/'upstream/runtime/host/window.cpp').read_text()
  start=source.index('            quickmenu::Command action = quickmenu::Command::none;',source.index('void service_system_settings()'))
  end=source.index('\n        }\n        page::host_complete',start)
  route=source[start:end]
  enumerate_begin=source.index('bool enumerate_audio_choices(')
  select_begin=source.index('bool select_audio_output(host_settings::Video& video',enumerate_begin)
  label_begin=source.index('std::string audio_output_label(',enumerate_begin)
  selector=source[enumerate_begin:label_begin]+source[select_begin:source.index('// once per video frame (from pace)',select_begin)]
  apply='if(g_pipe&&target.master_volume>=0)g_pipe->request_volume(target.master_volume);'
  apply+='if(g_pipe&&target.audio_mode>=0)g_pipe->request_adaptive(target.audio_mode==0);'
  apply += 'if(g_pipe&&target.audio_background>=0)g_pipe->request_muted(target.audio_background==1&&!g_desktop.focused());'
  self.assertIn(apply.split(';')[0]+';',source);self.assertGreater(source.index('if(g_pipe&&target.audio_mode>=0)'),source.index('if(const char *why=set_drawable())'))
  code=r'''
#include "settings.hpp"
#include "audio_output_device.hpp"
#include "quickmenu.hpp"
#include "at1_system_menu.hpp"
#include "stretch.hpp"
#include <cassert>
namespace page=ps2::at1_system_menu;

host_settings::Session g_settings;bool g_system_settings=false,g_system_advanced=false,g_system_audio=false,g_system_audio_levels=false,g_system_packs=false;
struct Desktop {bool focus=true;bool focused()const{return focus;}} g_desktop;
host_settings::Video g_live_video;
ps2sound::SoundPipe audio_pipe;ps2sound::SoundPipe* g_pipe=&audio_pipe;
struct AudioOutputOps {static inline bool available=true;static inline std::vector<std::string> names{"USB headphones","Speakers","Duplicate","Duplicate","音楽","0123456789012345678901234567890-too-long"};static bool enumerate(std::vector<std::string>&out){out=names;return available;}
 // Owner tracing is exercised by test_audio_output_recovery.py.
 template<class Call> auto trace_call(const char*,Call call){return call();}
} g_audio_ops;
ps2sound::OutputChoiceCache g_audio_choices;
std::uint64_t now=100;
std::uint64_t SDL_GetTicks64(){return now;}
/*SELECTOR*/
unsigned setter_calls=0;
bool setter(const host_settings::Video& target,std::string&){++setter_calls;/*APPLY*/g_live_video=target;return true;}
bool edit_player_setting(quickmenu::Command action,int){
 if(action==quickmenu::Command::settings){g_settings.edit();return true;}
 if(action==quickmenu::Command::apply)return g_settings.apply(100,setter);
 if(action==quickmenu::Command::cancel)return g_settings.cancel(setter);
 return false;
}
bool run(page::Command command,int step=1){page::HostRequest request{1,command,step};bool accepted=false;
/*ROUTE*/
return accepted;}
int main(int argc,char**argv){assert(argc==2);g_settings.path=argv[1];g_settings.current.master_volume=100;g_settings.current.audio_mode=0;g_settings.current.audio_background=0;g_settings.current.audio_buffer=1024;
 const auto all_outputs=AudioOutputOps::names;
 const std::string long_output="0123456789012345678901234567890-too-long";
 auto values=at1_player_settings::video_patch(g_settings.current);values["music_pack"]="music/Музыка.txt";
 at1_player_settings::atomic_ini(g_settings.path,values);
 assert(run(page::Command::begin)&&g_system_settings);assert(!run(page::Command::audio_mode));assert(run(page::Command::audio));
 assert(run(page::Command::audio_mode)&&g_settings.draft.audio_mode==1&&audio_pipe.adaptive_requested());
 assert(run(page::Command::apply)&&g_settings.preview&&!audio_pipe.adaptive_requested());
 assert(!run(page::Command::audio_mode));assert(run(page::Command::cancel)&&audio_pipe.adaptive_requested());
 assert(at1_player_settings::read_player(g_settings.path).at("audio_mode")=="adaptive");
 assert(run(page::Command::begin));assert(run(page::Command::audio));assert(run(page::Command::audio_mode));assert(run(page::Command::apply));
 assert(g_settings.tick(15100,true,setter)&&audio_pipe.adaptive_requested()); // timeout
 assert(run(page::Command::audio_mode));assert(run(page::Command::apply));
 assert(g_settings.tick(101,false,setter)&&audio_pipe.adaptive_requested()); // focus loss
 assert(run(page::Command::audio_mode));assert(run(page::Command::apply));assert(run(page::Command::apply));
 assert(!g_settings.preview&&g_settings.current.audio_mode==1&&!audio_pipe.adaptive_requested());
 values=at1_player_settings::read_player(g_settings.path);
 assert(values.at("audio_mode")=="direct"&&values.at("music_pack")=="music/Музыка.txt");
 assert(run(page::Command::advanced));assert(!run(page::Command::audio_mode));assert(run(page::Command::basic));assert(run(page::Command::audio));
 assert(run(page::Command::audio_mode,-1)&&g_settings.draft.audio_mode==0);assert(run(page::Command::apply));
 assert(audio_pipe.adaptive_requested());
 // Concurrent on-disk changes reject Keep and restore live audio to committed Direct.
 values["audio_mode"]="adaptive";at1_player_settings::atomic_ini(g_settings.path,values);
 assert(!run(page::Command::apply)&&!g_settings.preview&&!audio_pipe.adaptive_requested());
 assert(g_settings.note.starts_with("Not saved:"));
 assert(page::row_commands(false)[4]==page::Command::audio);
 assert(page::row_commands(true,true)[1]==page::Command::render_percent);
 at1_player_settings::Video unknown;assert(!at1_player_settings::video_patch(unknown).contains("audio_mode"));
 unknown.audio_mode=2;bool rejected=false;try{(void)at1_player_settings::video_patch(unknown);}catch(...){rejected=true;}assert(rejected);
 // New page fields save/restore through the same real transaction.
 at1_player_settings::atomic_ini(g_settings.path,at1_player_settings::video_patch(g_settings.current));
 assert(run(page::Command::cancel));assert(run(page::Command::begin));assert(run(page::Command::audio));
 assert(run(page::Command::background_audio)&&g_settings.draft.audio_background==1);
 assert(run(page::Command::audio_buffer)&&g_settings.draft.audio_buffer==2048);
 assert(run(page::Command::apply)&&!audio_pipe.muted_requested());
 assert(run(page::Command::apply));
 values=at1_player_settings::read_player(g_settings.path);
 assert(values.at("background_audio")=="mute"&&values.at("audio_buffer")=="2048");
 g_desktop.focus=false;/*FOCUS*/assert(audio_pipe.muted_requested());
 assert(run(page::Command::background_audio)&&g_settings.draft.audio_background==0);
 assert(run(page::Command::apply)&&!audio_pipe.muted_requested());
 assert(run(page::Command::cancel)&&audio_pipe.muted_requested());
 g_desktop.focus=true;/*FOCUS*/assert(!audio_pipe.muted_requested());
 assert(!at1_player_settings::video_patch(at1_player_settings::Video{}).contains("background_audio"));
 assert(!at1_player_settings::video_patch(at1_player_settings::Video{}).contains("audio_buffer"));
 auto env=at1_player_settings::audio_environment(at1_player_settings::Settings{});
 assert(env.at("PS2_AUDIO_BACKGROUND")=="play"&&env.at("PS2_AUDIO_BUFFER")=="1024");
 env=at1_player_settings::audio_environment(at1_player_settings::Settings{{"background_audio","mute"},{"audio_buffer","256"}});
 assert(env.at("PS2_AUDIO_BACKGROUND")=="mute"&&env.at("PS2_AUDIO_BUFFER")=="256");
 for(auto bad:{"0","255","4096","1024x"}){bool fail=false;try{(void)at1_player_settings::audio_environment(at1_player_settings::Settings{{"audio_buffer",bad}});}catch(...){fail=true;}assert(fail);}
 // Exact requested identity changes only after explicit action. No live reopen.
 assert(run(page::Command::begin));assert(run(page::Command::audio));
 g_settings.draft.audio_device="音楽";g_settings.draft.audio_device_known=true;
 assert(run(page::Command::background_audio));assert(g_settings.draft.audio_device=="音楽");
 assert(run(page::Command::audio_output));assert(g_settings.draft.audio_device.empty());
 assert(run(page::Command::audio_output));assert(g_settings.draft.audio_device==long_output);
 assert(run(page::Command::audio_output));assert(g_settings.draft.audio_device=="Speakers");
 assert(run(page::Command::audio_output));assert(g_settings.draft.audio_device=="USB headphones");
 assert(run(page::Command::audio_output));assert(g_settings.draft.audio_device=="音楽");
 assert(run(page::Command::audio_output));assert(g_settings.draft.audio_device.empty()); // skip only duplicate identities
 assert(run(page::Command::audio_output,-1));assert(g_settings.draft.audio_device=="音楽");
 assert(run(page::Command::apply)&&g_settings.preview); // mixed live background and next-boot output
 assert(!run(page::Command::audio_output));assert(run(page::Command::cancel));
 assert(!at1_player_settings::video_patch(at1_player_settings::Video{}).contains("audio_device"));
 assert(run(page::Command::begin));assert(run(page::Command::audio));
 assert(run(page::Command::audio_output)&&g_settings.draft.audio_device==long_output);
 assert(run(page::Command::audio_output)&&g_settings.draft.audio_device=="Speakers");
 const auto before_direct=setter_calls;
 assert(g_settings.restart_only());
 assert(run(page::Command::apply)&&!g_settings.preview&&setter_calls==before_direct);
 assert(at1_player_settings::read_player(g_settings.path).at("audio_device")=="Speakers");
 assert(run(page::Command::audio_buffer)&&g_settings.restart_only());
 assert(run(page::Command::apply)&&!g_settings.preview&&setter_calls==before_direct);
 assert(at1_player_settings::read_player(g_settings.path).at("audio_buffer")=="256");
 assert(g_live_video.audio_buffer==2048&&g_live_video.audio_device!="Speakers");
 AudioOutputOps::names.clear();assert(g_settings.current.audio_device=="Speakers");
 assert(run(page::Command::audio_output));assert(g_settings.draft.audio_device.empty()); // missing selected value -> explicit default
 assert(run(page::Command::cancel));assert(g_settings.current.audio_device=="Speakers");
 assert(run(page::Command::begin));assert(run(page::Command::audio));AudioOutputOps::available=false;
 assert(run(page::Command::audio_output));assert(g_settings.draft.audio_device.empty());assert(g_settings.note=="Names unavailable: default only");
 assert(run(page::Command::cancel));assert(g_settings.current.audio_device=="Speakers");
 assert(page::row_commands(false,true)[3]==page::Command::audio_output);
 // Save exact long/Unicode SDL identities, then exercise both draft Cancel
 // and mixed live-preview rollback without replacing them by display labels.
 AudioOutputOps::available=true;AudioOutputOps::names=all_outputs;
 assert(run(page::Command::begin)&&run(page::Command::audio));
 assert(run(page::Command::audio_output,-1)&&g_settings.draft.audio_device==long_output);
 const auto before_identity=setter_calls;
 assert(run(page::Command::apply)&&!g_settings.preview&&setter_calls==before_identity);
 const auto saved_long=at1_player_settings::read_player(g_settings.path);
 assert(saved_long.at("audio_device")==long_output&&g_settings.current.audio_device==long_output);
 assert(run(page::Command::audio_output,-1)&&g_settings.draft.audio_device.empty());
 assert(run(page::Command::audio_output,-1)&&g_settings.draft.audio_device=="音楽");
 assert(run(page::Command::cancel)&&g_settings.current.audio_device==long_output);
 assert(at1_player_settings::read_player(g_settings.path)==saved_long);
 assert(run(page::Command::begin)&&run(page::Command::audio));
 assert(run(page::Command::audio_output,-1)&&run(page::Command::audio_output,-1));
 assert(g_settings.draft.audio_device=="音楽");
 assert(run(page::Command::apply)&&!g_settings.preview&&setter_calls==before_identity);
 const auto saved_unicode=at1_player_settings::read_player(g_settings.path);
 assert(saved_unicode.at("audio_device")=="音楽"&&g_settings.current.audio_device=="音楽");
 assert(run(page::Command::audio_output)&&run(page::Command::audio_output));
 assert(g_settings.draft.audio_device==long_output);
 assert(run(page::Command::background_audio)&&run(page::Command::apply)&&g_settings.preview);
 assert(at1_player_settings::read_player(g_settings.path)==saved_unicode);
 assert(run(page::Command::cancel)&&g_settings.current.audio_device=="音楽"&&g_settings.draft.audio_device=="音楽");
 assert(at1_player_settings::read_player(g_settings.path)==saved_unicode);
 assert(run(page::Command::begin)&&run(page::Command::audio));
 assert(run(page::Command::audio_output)&&run(page::Command::audio_output)&&g_settings.draft.audio_device==long_output);
 assert(run(page::Command::background_audio)&&run(page::Command::apply)&&g_settings.preview);
 assert(g_settings.tick(15100,true,setter)&&!g_settings.preview);
 assert(g_settings.current.audio_device=="音楽"&&g_settings.draft.audio_device=="音楽");
 assert(at1_player_settings::read_player(g_settings.path)==saved_unicode);
 assert(run(page::Command::cancel));
 // Real menu transaction: invalid/missing pack restores ordinary Audio,
 // a valid installed pack saves only its cold choice, and custom paths survive.
 using soundtrack=at1_player_settings::Soundtrack;
 assert(run(page::Command::begin)&&run(page::Command::audio));
 assert(page::row_commands(false,true)[4]==page::Command::audio_levels);
 assert(run(page::Command::audio_levels));
 assert(!run(page::Command::soundtrack)&&g_settings.note=="Soundtrack pack unavailable");
 assert(run(page::Command::cancel));
 values=at1_player_settings::read_player(g_settings.path);
 values["music_pack"]="music/Музыка.txt";
 at1_player_settings::atomic_ini(g_settings.path,values);
 g_settings.boot.soundtrack=g_settings.current.soundtrack=soundtrack::original;
 assert(run(page::Command::begin)&&!run(page::Command::soundtrack));
 assert(run(page::Command::audio)&&run(page::Command::audio_levels)&&page::row_commands(false,true,false,true,false,false,false,true)[1]==page::Command::soundtrack);
 assert(run(page::Command::soundtrack)&&g_settings.draft.soundtrack==soundtrack::installed&&g_settings.restart_only());
 assert(run(page::Command::cancel)&&at1_player_settings::read_player(g_settings.path)==values);
 assert(run(page::Command::begin)&&run(page::Command::audio)&&run(page::Command::audio_levels)&&run(page::Command::soundtrack));
 const auto before_soundtrack=setter_calls;
 assert(run(page::Command::apply)&&setter_calls==before_soundtrack&&!g_settings.preview);
 values=at1_player_settings::read_player(g_settings.path);
 assert(values.at("soundtrack")=="installed"&&values.at("music_pack")=="music/Музыка.txt");
 assert(g_settings.note=="Saved. Restart to apply."&&g_settings.boot.soundtrack==soundtrack::original);
 g_settings.boot.soundtrack=g_settings.current.soundtrack=at1_player_settings::soundtrack(values.at("soundtrack"));
 assert(run(page::Command::cancel)&&run(page::Command::begin)&&run(page::Command::audio));
 assert(run(page::Command::audio_levels)&&run(page::Command::soundtrack)&&run(page::Command::apply)&&setter_calls==before_soundtrack);
 assert(at1_player_settings::read_player(g_settings.path).at("soundtrack")=="original");

 // Native master gain: draft -> preview -> cancel/timeout/focus/keep.
 assert(run(page::Command::cancel)&&run(page::Command::begin)&&run(page::Command::audio));
 assert(run(page::Command::basic)&&!run(page::Command::master_volume)&&run(page::Command::audio));
 assert(run(page::Command::audio_levels)&&g_system_audio_levels);
 assert(run(page::Command::master_volume,-1)&&g_settings.draft.master_volume==95);
 assert(audio_pipe.volume_requested()==100);
 assert(!g_settings.restart_only());
 assert(run(page::Command::apply)&&audio_pipe.volume_requested()==95&&g_settings.preview);
 assert(run(page::Command::cancel)&&audio_pipe.volume_requested()==100);
 assert(run(page::Command::begin)&&run(page::Command::audio_levels)&&run(page::Command::master_volume,-1));
 assert(run(page::Command::apply)&&g_settings.tick(15100,true,setter)&&audio_pipe.volume_requested()==100);
 assert(run(page::Command::master_volume,-1)&&run(page::Command::apply));
 assert(g_settings.tick(101,false,setter)&&audio_pipe.volume_requested()==100);
 assert(run(page::Command::master_volume,-1)&&run(page::Command::apply)&&run(page::Command::apply));
 assert(audio_pipe.volume_requested()==95&&g_settings.current.master_volume==95);
 assert(at1_player_settings::read_player(g_settings.path).at("master_volume")=="95");
 for(int i=0;i<30;++i)assert(run(page::Command::master_volume,-1));
 assert(g_settings.draft.master_volume==0);
 for(int i=0;i<30;++i)assert(run(page::Command::master_volume,1));
 assert(g_settings.draft.master_volume==100);
 assert(run(page::Command::audio)&&!g_system_audio_levels);
 auto volume_env=at1_player_settings::audio_environment(at1_player_settings::Settings{{"master_volume","25"}});
 assert(volume_env.at("PS2_MASTER_VOLUME")=="25");
 for(auto bad:{"-1","101","1x","1.0",""}){bool fail=false;try{(void)at1_player_settings::audio_environment(at1_player_settings::Settings{{"master_volume",bad}});}catch(...){fail=true;}assert(fail);}
 // No output device is required to edit/commit the request.
 g_pipe=nullptr;std::string error;assert(setter(g_settings.current,error));
}
'''
  with tempfile.TemporaryDirectory() as folder:
   folder=Path(folder);src=folder/'test.cpp';src.write_text(code.replace('/*ROUTE*/',route).replace('/*APPLY*/',apply).replace('/*SELECTOR*/',selector).replace('/*FOCUS*/','if(g_pipe)g_pipe->request_muted(g_live_video.audio_background==1&&!g_desktop.focused());'));exe=folder/'test'
   subprocess.run(['g++','-std=c++20','-O1','-Wall','-Wextra','-Werror','-pthread','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/host'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(src),str(ROOT/'upstream/runtime/host/stretch.cpp'),'-o',str(exe)],check=True,timeout=60)
   subprocess.run([str(exe),str(folder/'player.ini')],check=True,timeout=15)
if __name__=='__main__':unittest.main()
