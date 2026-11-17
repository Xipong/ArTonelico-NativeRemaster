from pathlib import Path
import subprocess,tempfile,unittest
ROOT=Path(__file__).resolve().parents[1]
class SystemAudio(unittest.TestCase):
 def test_real_host_route_transaction(self):
  source=(ROOT/'upstream/runtime/host/window.cpp').read_text()
  start=source.index('            quickmenu::Command action = quickmenu::Command::none;',source.index('void service_system_settings()'))
  end=source.index('\n        }\n        page::host_complete',start)
  route=source[start:end]
  apply='if(g_pipe&&target.audio_mode>=0)g_pipe->request_adaptive(target.audio_mode==0);'
  self.assertIn(apply,source);self.assertGreater(source.index(apply),source.index('if(!set_window(target))'))
  code=r'''
#include "settings.hpp"
#include "at1_system_menu.hpp"
#include "stretch.hpp"
#include <cassert>
namespace page=ps2::at1_system_menu;
namespace quickmenu {enum class Command{none,settings,resolution,fullscreen,fps,cursor,scale,apply,cancel};}
host_settings::Session g_settings;bool g_system_settings=false,g_system_advanced=false;
ps2sound::SoundPipe audio_pipe;ps2sound::SoundPipe* g_pipe=&audio_pipe;
bool setter(const host_settings::Video& target,std::string&){/*APPLY*/return true;}
bool edit_player_setting(quickmenu::Command action,int){
 if(action==quickmenu::Command::settings){g_settings.edit();return true;}
 if(action==quickmenu::Command::apply)return g_settings.apply(100,setter);
 if(action==quickmenu::Command::cancel)return g_settings.cancel(setter);
 return false;
}
bool run(page::Command command,int step=1){page::HostRequest request{1,command,step};bool accepted=false;
/*ROUTE*/
return accepted;}
int main(int argc,char**argv){assert(argc==2);g_settings.path=argv[1];g_settings.current.audio_mode=0;
 auto values=at1_player_settings::video_patch(g_settings.current);values["music_pack"]="music/Музыка.txt";
 at1_player_settings::atomic_ini(g_settings.path,values);
 assert(run(page::Command::begin)&&g_system_settings);
 assert(run(page::Command::audio_mode)&&g_settings.draft.audio_mode==1&&audio_pipe.adaptive_requested());
 assert(run(page::Command::apply)&&g_settings.preview&&!audio_pipe.adaptive_requested());
 assert(!run(page::Command::audio_mode));assert(run(page::Command::cancel)&&audio_pipe.adaptive_requested());
 assert(at1_player_settings::read_player(g_settings.path).at("audio_mode")=="adaptive");
 assert(run(page::Command::begin));assert(run(page::Command::audio_mode));assert(run(page::Command::apply));
 assert(g_settings.tick(15100,true,setter)&&audio_pipe.adaptive_requested()); // timeout
 assert(run(page::Command::audio_mode));assert(run(page::Command::apply));
 assert(g_settings.tick(101,false,setter)&&audio_pipe.adaptive_requested()); // focus loss
 assert(run(page::Command::audio_mode));assert(run(page::Command::apply));assert(run(page::Command::apply));
 assert(!g_settings.preview&&g_settings.current.audio_mode==1&&!audio_pipe.adaptive_requested());
 values=at1_player_settings::read_player(g_settings.path);
 assert(values.at("audio_mode")=="direct"&&values.at("music_pack")=="music/Музыка.txt");
 assert(run(page::Command::advanced));assert(!run(page::Command::audio_mode));assert(run(page::Command::basic));
 assert(run(page::Command::audio_mode,-1)&&g_settings.draft.audio_mode==0);assert(run(page::Command::apply));
 assert(audio_pipe.adaptive_requested());
 // Concurrent on-disk changes reject Keep and restore live audio to committed Direct.
 values["audio_mode"]="adaptive";at1_player_settings::atomic_ini(g_settings.path,values);
 assert(!run(page::Command::apply)&&!g_settings.preview&&!audio_pipe.adaptive_requested());
 assert(g_settings.note.starts_with("Not saved:"));
 assert(page::row_commands(false)[4]==page::Command::audio_mode);
 assert(page::row_commands(true)[1]==page::Command::scale);
 at1_player_settings::Video unknown;assert(!at1_player_settings::video_patch(unknown).contains("audio_mode"));
 unknown.audio_mode=2;bool rejected=false;try{(void)at1_player_settings::video_patch(unknown);}catch(...){rejected=true;}assert(rejected);
 // No output device is required to edit/commit the request.
 g_pipe=nullptr;std::string error;assert(setter(g_settings.current,error));
}
'''
  with tempfile.TemporaryDirectory() as folder:
   folder=Path(folder);src=folder/'test.cpp';src.write_text(code.replace('/*ROUTE*/',route).replace('/*APPLY*/',apply));exe=folder/'test'
   subprocess.run(['g++','-std=c++20','-O1','-Wall','-Wextra','-Werror','-pthread','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/host'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(src),str(ROOT/'upstream/runtime/host/stretch.cpp'),'-o',str(exe)],check=True,timeout=60)
   subprocess.run([str(exe),str(folder/'player.ini')],check=True,timeout=15)
if __name__=='__main__':unittest.main()
