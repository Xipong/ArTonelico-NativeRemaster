import os
from pathlib import Path
import unittest,subprocess,tempfile,json
ROOT=Path(__file__).resolve().parents[2]
class LoopCaptureTest(unittest.TestCase):
 def test_ubsan(self):
  with tempfile.TemporaryDirectory() as tmp:
   exe=Path(tmp)/'capture'
   subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O0','-Wall','-Wextra','-Werror','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(ROOT/'tests/audio/native_music_loop_capture_cpu.cpp'),str(ROOT/'native/at1_native_music.cpp'),'-o',str(exe)],check=True)
   result=subprocess.run([str(exe)],check=True,capture_output=True,text=True)
   data=json.loads(result.stdout);self.assertEqual(data['dropped'],73);self.assertEqual(len(data['records']),128)
if __name__=='__main__':unittest.main()
