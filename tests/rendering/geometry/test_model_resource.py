"""Focused original-model identity/lifetime test; no game build or assets needed."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
ROOT=Path(__file__).resolve().parents[3]
class ModelResource(unittest.TestCase):
    def test_identity_and_lifetime(self):
        with tempfile.TemporaryDirectory(prefix='at1-model-resource-') as tmp:
            binary=Path(tmp)/'test'
            subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O1','-g0',
                '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
                '-I'+str(ROOT/'native'),str(ROOT/'tests/rendering/geometry/model_resource.cpp'),'-o',str(binary)],check=True,timeout=120)
            inputs=[]
            if directory:=os.environ.get('AT1_PRIVATE_MODELS'):
                inputs=[str(Path(directory)/f'grathno_{color}.bin') for color in ('red','green','blue','purple')]
            subprocess.run([str(binary),*inputs],check=True,timeout=30,
                env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0:halt_on_error=1'})
if __name__=='__main__':unittest.main()
