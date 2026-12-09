"""Native source-owned capture transport and real SDL event boundary (NO GAME)."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile
import unittest
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from sdl_host_build import sdl_flags

ROOT=Path(__file__).resolve().parents[2]
class PointerDrag(unittest.TestCase):
    def run_fixture(self,source,sdl=False):
        compiler=shlex.split(os.environ.get('CXX','g++'))
        flags, libs = sdl_flags() if sdl else ([], [])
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
