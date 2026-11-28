"""Dormant ABI and optional controlled private-original lifecycle; no game build."""
import os, subprocess, tempfile, unittest
from pathlib import Path
ROOT=Path(__file__).resolve().parents[3]
class ModelHooks(unittest.TestCase):
 def test_abi_and_optional_lifecycle(self):
  deps=Path(os.environ.get('AT1_MODEL_RUNTIME_DEPS',ROOT/'upstream/runtime/runtime/include'))
  with tempfile.TemporaryDirectory(prefix='at1-model-hooks-') as tmp:
   binary=Path(tmp)/'test'
   subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-mavx2','-O1','-g0','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'native'),'-I'+str(deps),str(ROOT/'tests/rendering/geometry/model_resource_hooks.cpp'),'-o',str(binary)],check=True,timeout=120)
   args=[]
   if elf:=os.environ.get('AT1_MODEL_ELF'):
    models=Path(os.environ['AT1_PRIVATE_MODELS']);args=[elf,*[str(models/f'grathno_{c}.bin') for c in ('red','green','blue','purple')]]
   subprocess.run([str(binary),*args],check=True,timeout=60,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0:halt_on_error=1'})
if __name__=='__main__':unittest.main()
