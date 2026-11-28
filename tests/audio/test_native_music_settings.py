import os
from pathlib import Path
import subprocess,tempfile,unittest
ROOT=Path(__file__).resolve().parents[2]
class NativeMusicSettings(unittest.TestCase):
 def test_unicode_persistence_and_staged_selection(self):
  with tempfile.TemporaryDirectory() as folder:
   folder=Path(folder);exe=folder/'settings'
   subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O1','-Wall','-Wextra','-Werror','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(ROOT/'native'),str(ROOT/'tests/audio/native_music_settings_cpu.cpp'),'-o',str(exe)],check=True,timeout=60)
   subprocess.run([str(exe),str(folder)],check=True,timeout=10)
 def test_canonical_settings_owner(self):
  self.assertTrue((ROOT/'native/at1_player_settings.hpp').is_file())
  self.assertFalse((ROOT/'upstream/runtime/host/at1_player_settings.hpp').exists())
if __name__=='__main__':unittest.main()
