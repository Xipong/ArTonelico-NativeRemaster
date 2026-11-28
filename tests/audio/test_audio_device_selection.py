from pathlib import Path
import json,os,subprocess,tempfile,unittest
ROOT=Path(__file__).resolve().parents[2]
class AudioDeviceSelection(unittest.TestCase):
 def test_native_adapter_and_inventory(self):
  include=os.environ.get('AT1_SDL_INCLUDE');library=os.environ.get('AT1_SDL_LIBRARY')
  if not include or not library:self.skipTest('requires installed SDL2 headers/library')
  source=(ROOT/'upstream/runtime/host/window.cpp').read_text()
  adapter=source[source.index('struct AudioOutputOps {'):source.index('\nvoid write_audio_dumps() {',source.index('struct AudioOutputOps {'))]
  inventory=source[source.index('int list_audio_outputs('):source.index('// Diagnostic only: native CPU/GPU readback',source.index('int list_audio_outputs('))]
  harness=(ROOT/'tests/audio/audio_device_selection_cpu.cpp').read_text().replace('// INSERT_PRODUCTION_ADAPTER',adapter).replace('// INSERT_PRODUCTION_INVENTORY',inventory)
  with tempfile.TemporaryDirectory() as folder:
   folder=Path(folder);src=folder/'test.cpp';src.write_text(harness);exe=folder/'test';host=ROOT/'upstream/runtime/host'
   subprocess.run(['g++','-std=c++20','-O1','-Wall','-Wextra','-Werror','-Wno-misleading-indentation','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(host),'-I'+str(ROOT/'native'),'-I'+include,str(src),str(host/'stretch.cpp'),library,'-pthread','-o',str(exe)],check=True,timeout=60)
   result=subprocess.run([str(exe)],check=True,text=True,capture_output=True,timeout=15)
   report=json.loads(result.stdout);self.assertEqual(report['devices'],[{'name':'Наушники "USB"\\音楽','unique':True}]);self.assertEqual(report['default_request'],'');print(result.stderr.splitlines()[-1])
 def test_cli_and_native_output_wiring(self):
  main=(ROOT/'upstream/runtime/host/main.cpp').read_text();self.assertLess(main.index('== "--list-audio-devices"'),main.index('const std::string program'))
  self.assertIn('return list_audio_outputs(std::cout);',main)
  window=(ROOT/'upstream/runtime/host/window.cpp').read_text()
  self.assertIn('g_audio_ops.requested_name=ps2::os::env("PS2_AUDIO_DEVICE");',window)
  self.assertIn('video.audio_device=choices[index];video.audio_device_known=true;',window)
  self.assertIn('{L"--audio-device", L"audio_device"}',(ROOT/'native/port_launcher.cpp').read_text())
 def test_shared_unicode_validation_and_persistence(self):
  code=r'''
#include "at1_player_settings.hpp"
#include <cassert>
int main(int argc,char**argv){assert(argc==2);using namespace at1_player_settings;
 auto wide=audio_environment(std::map<std::wstring,std::wstring>{{L"audio_device",L"Наушники 音楽"}});
 assert(wide.at(L"PS2_AUDIO_DEVICE")==L"Наушники 音楽");
 valid_audio_device(std::u16string(u"音楽 \U0001f3b5"));
 for(const auto& invalid:{std::u16string(1,char16_t(0xd800)),std::u16string(1,char16_t(0xdc00))}){bool failed=false;try{valid_audio_device(invalid);}catch(...){failed=true;}assert(failed);}
 for(const auto& invalid:{std::string("bad\nname"),std::string("bad\0name",8),std::string("\xff",1),std::string(" name"),std::string("name ")}){bool failed=false;try{audio_environment(Settings{{"audio_device",invalid}});}catch(...){failed=true;}assert(failed);}
 std::wstring large(400,L'音');bool failed=false;try{valid_audio_device(large);}catch(...){failed=true;}assert(failed);
 auto env=audio_environment(Settings{});assert(env.at("PS2_AUDIO_DEVICE").empty());
 Settings values{{"audio_device","Наушники 音楽"},{"music_pack","music/pack.txt"}};atomic_ini(argv[1],values);
 auto expected=read_player(argv[1]);Video next;next.fps=144;next.audio_background=1;
 auto saved=save_video(argv[1],expected,next);assert(saved.at("audio_device")=="Наушники 音楽"&&saved.at("music_pack")=="music/pack.txt");
 auto direct=next;direct.audio_mode=1;
 saved=save_video(argv[1],saved,direct,&next);assert(saved.at("audio_device")=="Наушники 音楽"&&saved.at("audio_mode")=="direct");
 auto system_default=direct;system_default.audio_device_known=true;system_default.audio_device.clear();
 saved=save_video(argv[1],saved,system_default,&direct);
 assert(saved.at("audio_device").empty()&&saved.at("music_pack")=="music/pack.txt");
 assert(audio_environment(read_player(argv[1])).at("PS2_AUDIO_DEVICE").empty());
}
'''
  with tempfile.TemporaryDirectory() as folder:
   folder=Path(folder);src=folder/'unicode.cpp';src.write_text(code);exe=folder/'unicode'
   subprocess.run(['g++','-std=c++20','-Wall','-Wextra','-Werror','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(ROOT/'native'),str(src),'-o',str(exe)],check=True,timeout=30)
   subprocess.run([str(exe),str(folder/'player.ini')],check=True,timeout=10)
if __name__=='__main__':unittest.main()
