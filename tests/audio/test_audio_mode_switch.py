from pathlib import Path
import subprocess,tempfile,unittest
ROOT=Path(__file__).resolve().parents[2]
class SoundPipeTransitions(unittest.TestCase):
 @classmethod
 def setUpClass(cls):
  folder=tempfile.TemporaryDirectory();cls.addClassCleanup(folder.cleanup)
  cls.exe=Path(folder.name)/'sound-pipe-transitions';host=ROOT/'upstream/runtime/host'
  subprocess.run(['g++','-std=c++20','-O1','-Wall','-Wextra','-Werror','-pthread','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(host),str(ROOT/'tests/audio/audio_mode_switch_cpu.cpp'),str(host/'stretch.cpp'),'-o',str(cls.exe)],check=True,timeout=45)
 def test_output_gate_preserves_source_clock(self):
  subprocess.run([str(self.exe),'background'],check=True,timeout=15)
 def test_callback_boundary(self):
  subprocess.run([str(self.exe),'mode-switch'],check=True,timeout=15)
if __name__=='__main__':unittest.main()
