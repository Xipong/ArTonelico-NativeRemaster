from pathlib import Path
import unittest,subprocess,tempfile
ROOT=Path(__file__).resolve().parents[2]
class DirectOutput(unittest.TestCase):
 def test_actual_pipe_ubsan(self):
  with tempfile.TemporaryDirectory() as tmp:
   exe=Path(tmp)/'direct';host=ROOT/'upstream/runtime/host'
   subprocess.run(['g++','-std=c++20','-O1','-Wall','-Wextra','-Werror','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(host),'-I'+str(ROOT/'native'),str(ROOT/'tests/audio/audio_direct_output_cpu.cpp'),str(host/'stretch.cpp'),'-o',str(exe)],check=True)
   subprocess.run([str(exe)],check=True)
if __name__=='__main__':unittest.main()
