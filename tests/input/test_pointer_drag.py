"""Native source-owned capture transport and real SDL event boundary (NO GAME)."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest
ROOT=Path(__file__).resolve().parents[2]
class PointerDrag(unittest.TestCase):
    def run_fixture(self,source,sdl=False):
        compiler=shlex.split(os.environ.get('CXX','g++'))
        flags=[];libs=[]
        if sdl:
            if os.environ.get('SDL2_INCLUDE_DIR'):
                flags=['-I'+os.environ['SDL2_INCLUDE_DIR']];libs=[os.environ.get('SDL2_LIBRARY','-lSDL2')]
            elif shutil.which('sdl2-config'):
                flags=shlex.split(subprocess.check_output(['sdl2-config','--cflags'],text=True));libs=shlex.split(subprocess.check_output(['sdl2-config','--libs'],text=True))
            else:self.skipTest('SDL2 development headers unavailable')
        with tempfile.TemporaryDirectory() as directory:
            binary=str(Path(directory)/'drag')
            command=[*compiler,'-std=c++20','-O1','-g','-pthread','-I'+str(ROOT/'upstream/runtime/host'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(ROOT/'native'),*flags,str(ROOT/'tests'/source)]
            if sdl:command+=[str(ROOT/'upstream/runtime/host/keymap.cpp')]
            if os.environ.get('AT1_SYSTEM_MENU_SANITIZE')=='1':command+=['-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie']
            subprocess.run([*command,*libs,'-o',binary],check=True,timeout=90)
            subprocess.run([binary],check=True,timeout=30)
    def test_transport(self):self.run_fixture('native_pointer_drag.cpp')
    def test_sdl(self):self.run_fixture('host_pointer_drag.cpp',True)
if __name__=='__main__':unittest.main()
