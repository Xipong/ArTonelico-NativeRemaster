import os
from pathlib import Path
import unittest,subprocess,tempfile
ROOT=Path(__file__).resolve().parents[2]
class LoopMapperTest(unittest.TestCase):
 def test_ubsan(self):
  with tempfile.TemporaryDirectory() as tmp:
   exe=Path(tmp)/'mapper'
   subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O0','-Wall','-Wextra','-Werror','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(ROOT/'tests/audio/native_music_loop_mapper_cpu.cpp'),str(ROOT/'native/at1_native_music.cpp'),'-o',str(exe)],check=True)
   subprocess.run([str(exe)],check=True)
if __name__=='__main__':unittest.main()
