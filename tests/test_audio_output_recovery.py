from pathlib import Path
import os,subprocess,tempfile,unittest
ROOT=Path(__file__).resolve().parents[1]
class OutputRecovery(unittest.TestCase):
 def test_lifecycle_and_actual_pipe(self):
  with tempfile.TemporaryDirectory() as folder:
   exe=Path(folder)/'recovery';host=ROOT/'upstream/runtime/host'
   subprocess.run(['g++','-std=c++20','-O1','-Wall','-Wextra','-Werror','-Wno-misleading-indentation','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(host),str(ROOT/'tests/audio_output_recovery_cpu.cpp'),str(host/'stretch.cpp'),'-o',str(exe)],check=True,timeout=60)
   subprocess.run([str(exe)],check=True,timeout=15)
 def test_real_sdl_dummy_callbacks_and_production_adapter(self):
  include=os.environ.get('AT1_SDL_INCLUDE');library=os.environ.get('AT1_SDL_LIBRARY')
  if not include or not library:self.skipTest('requires installed SDL2 headers/library for real dummy-device test')
  source=(ROOT/'upstream/runtime/host/window.cpp').read_text()
  adapter=source[source.index('struct AudioOutputOps {'):source.index('\nvoid write_audio_dumps() {',source.index('struct AudioOutputOps {'))]
  beep=source[source.index('struct Tone {'):source.index("// The sound chip's batches")]
  harness=(ROOT/'tests/audio_output_sdl_cpu.cpp').read_text().replace('// INSERT_PRODUCTION_ADAPTER',adapter).replace('// INSERT_PRODUCTION_BEEP',beep)
  with tempfile.TemporaryDirectory() as folder:
   folder=Path(folder);src=folder/'sdl.cpp';src.write_text(harness);exe=folder/'sdl';host=ROOT/'upstream/runtime/host'
   subprocess.run(['g++','-std=c++20','-O1','-Wall','-Wextra','-Werror','-Wno-misleading-indentation','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(host),'-I'+include,str(src),str(host/'stretch.cpp'),library,'-pthread','-o',str(exe)],check=True,timeout=60)
   subprocess.run([str(exe)],check=True,timeout=15)
 def test_owner_wiring(self):
  source=(ROOT/'upstream/runtime/host/window.cpp').read_text()
  self.assertIn('audio_device_event(e.adevice)',source)
  self.assertIn('recover_audio_device(); // after draining events',source)
  self.assertIn('g_audio.stop(g_audio_ops); // callback finishes',source)
  self.assertIn('if (g_audio.id() &&',source)
  self.assertIn('else if (kind > 0)',source)
  self.assertIn('SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER)',source)
  self.assertNotIn('SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO',source)
if __name__=='__main__':unittest.main()
