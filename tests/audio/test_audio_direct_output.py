from pathlib import Path
import unittest,subprocess,tempfile
ROOT=Path(__file__).resolve().parents[2]
class DirectOutput(unittest.TestCase):
 def test_actual_pipe_ubsan(self):
  with tempfile.TemporaryDirectory() as tmp:
   exe=Path(tmp)/'direct';host=ROOT/'upstream/runtime/host'
   subprocess.run(['g++','-std=c++20','-O1','-Wall','-Wextra','-Werror','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(host),'-I'+str(ROOT/'native'),str(ROOT/'tests/audio/audio_direct_output_cpu.cpp'),str(host/'stretch.cpp'),'-o',str(exe)],check=True)
   subprocess.run([str(exe)],check=True)
 def test_actual_launcher_plan(self):
  source=(ROOT/'native/port_launcher.cpp').read_text()
  start=source.index('const W audio_mode=')
  end=source.index(';',source.index('at1_player_settings::audio_environment(settings)',start))+1
  fragment=source[start:end]
  self.assertIn('{L"--audio-mode", L"audio_mode"}',source);self.assertIn('--audio-mode adaptive|direct',source)
  harness=r'''
#include "at1_player_settings.hpp"
#include <cassert>
#include <iostream>
using W=std::wstring;using Settings=std::map<W,W>;
void require(bool yes,const std::string& why){if(!yes)throw std::runtime_error(why);}
struct Plan{Settings environment;};
Plan run(Settings settings){Plan p;
'''+fragment+r'''
return p;}
int main(){
 auto initial=run({});assert(initial.environment.at(L"PS2_AUDIO_STRETCH")==L"1"&&initial.environment.at(L"PS2_NO_BEEP")==L"0");
 assert(initial.environment.at(L"PS2_AUDIO_BACKGROUND")==L"play"&&initial.environment.at(L"PS2_AUDIO_BUFFER")==L"1024");
 assert(initial.environment.at(L"PS2_AUDIO_DEVICE").empty());
 auto named=run({{L"audio_device",L"Наушники USB"}});assert(named.environment.at(L"PS2_AUDIO_DEVICE")==L"Наушники USB");
 bool bad_device=false;try{run({{L"audio_device",L"bad\nname"}});}catch(...){bad_device=true;}assert(bad_device);
 auto background=run({{L"background_audio",L"mute"},{L"audio_buffer",L"512"}});
 assert(background.environment.at(L"PS2_AUDIO_BACKGROUND")==L"mute"&&background.environment.at(L"PS2_AUDIO_BUFFER")==L"512");
 for(auto invalid:{L"0",L"4096",L"512x"}){bool bad=false;try{run({{L"audio_buffer",invalid}});}catch(...){bad=true;}assert(bad);}
 bool bad_background=false;try{run({{L"background_audio",L"pause"}});}catch(...){bad_background=true;}assert(bad_background);
 auto direct=run({{L"audio_mode",L"direct"}});assert(direct.environment.at(L"PS2_AUDIO_STRETCH")==L"0"&&direct.environment.at(L"PS2_NO_BEEP")==L"1");
 auto adaptive=run({{L"audio_mode",L"adaptive"}});assert(adaptive.environment==initial.environment);
 for(auto invalid:{L"",L"surround",L"24bit",L"Direct"}){bool bad=false;try{run({{L"audio_mode",invalid}});}catch(...){bad=true;}assert(bad);}
 const auto ini=at1_player_settings::parse("[launcher]\naudio_mode=direct\n");assert(ini.at("audio_mode")=="direct");
 assert(at1_player_settings::player_keys.count("audio_mode"));
 std::cout<<"direct/adaptive production launcher plan and INI PASS\n";
}
'''
  with tempfile.TemporaryDirectory() as tmp:
   p=Path(tmp)/'test.cpp';p.write_text(harness);exe=Path(tmp)/'test'
   subprocess.run(['g++','-std=c++20','-Wall','-Wextra','-Werror','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(ROOT/'native'),str(p),'-o',str(exe)],check=True)
   subprocess.run([str(exe)],check=True)
  self.assertEqual((ROOT/'native/at1_player_settings.hpp').read_bytes(),(ROOT/'upstream/runtime/host/at1_player_settings.hpp').read_bytes())
if __name__=='__main__':unittest.main()
