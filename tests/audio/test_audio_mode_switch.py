from pathlib import Path
import subprocess,tempfile,unittest
ROOT=Path(__file__).resolve().parents[2]
class ModeSwitch(unittest.TestCase):
 def test_callback_boundary(self):
  with tempfile.TemporaryDirectory() as folder:
   exe=Path(folder)/'switch';host=ROOT/'upstream/runtime/host'
   subprocess.run(['g++','-std=c++20','-O1','-Wall','-Wextra','-Werror','-pthread','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(host),str(ROOT/'tests/audio/audio_mode_switch_cpu.cpp'),str(host/'stretch.cpp'),'-o',str(exe)],check=True,timeout=45)
   subprocess.run([str(exe)],check=True,timeout=15)
if __name__=='__main__':unittest.main()
