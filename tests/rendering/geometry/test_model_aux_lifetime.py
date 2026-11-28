"""Bounded diagnostic auxiliary identity/ticket tests; no private inputs required."""
import os, subprocess, tempfile, unittest
from pathlib import Path
ROOT=Path(__file__).resolve().parents[3]
class ModelAuxiliary(unittest.TestCase):
 def test_lifetime(self):
  with tempfile.TemporaryDirectory(prefix='at1-model-aux-') as tmp:
   binary=Path(tmp)/'test'
   subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O1','-g0','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'native'),str(ROOT/'tests/rendering/geometry/model_aux_lifetime.cpp'),'-o',str(binary)],check=True,timeout=120)
   subprocess.run([str(binary)],check=True,timeout=30,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0:halt_on_error=1'})
if __name__=='__main__':unittest.main()
