"""Behavior-preserving native presentation transport and staged dependency."""
from pathlib import Path
import os,shlex,subprocess,sys
ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
def test_presentation_exchange(tmp_path):
 source=ROOT/'native/at1_presentation_exchange.hpp'
 assert source.read_bytes()==(ROOT/'upstream/runtime/runtime/include'/source.name).read_bytes()
 import instrument_pointer_units as pointer
 import build_windows as build
 path='native/at1_presentation_exchange.hpp'
 assert path in pointer.DESKTOP_SOURCES
 assert build.DESKTOP_NATIVE_SOURCES[path]=='runtime/include/at1_presentation_exchange.hpp'
 exe=tmp_path/'exchange'
 cmd=shlex.split(os.environ.get('CXX','g++'))+['-std=c++20','-Wall','-Wextra','-Werror','-pthread','-I'+str(ROOT/'native'),str(ROOT/'tests/presentation_exchange.cpp'),'-o',str(exe)]
 if os.environ.get('AT1_SYSTEM_MENU_SANITIZE')=='1':cmd+=['-fsanitize=address,undefined','-fno-omit-frame-pointer']
 subprocess.run(cmd,check=True,timeout=60);subprocess.run([str(exe)],check=True,timeout=30)
