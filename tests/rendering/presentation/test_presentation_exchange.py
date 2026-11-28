"""Native presentation transport and history, with independent policy oracles."""
from pathlib import Path
import os,shlex,subprocess,sys
ROOT=Path(__file__).resolve().parents[3]
sys.path.insert(0,str(ROOT/'tools'))
def test_presentation_exchange(tmp_path):
 import instrument_pointer_units as pointer
 import build_windows as build
 for header in ('at1_presentation_exchange.hpp','at1_presented_history.hpp'):
  source=ROOT/'native'/header
  path='native/'+header
  assert path in pointer.DESKTOP_SOURCES
  assert build.DESKTOP_NATIVE_SOURCES[path]==path
  assert source.is_file()
  assert not (ROOT/'upstream/runtime/runtime/include'/header).exists()
 exe=tmp_path/'exchange'
 cmd=shlex.split(os.environ.get('CXX','g++'))+['-std=c++20','-Wall','-Wextra','-Werror','-pthread','-I'+str(ROOT/'native'),str(ROOT/'tests/rendering/presentation/presentation_exchange.cpp'),'-o',str(exe)]
 if os.environ.get('AT1_SYSTEM_MENU_SANITIZE')=='1':cmd+=['-fsanitize=address,undefined','-fno-omit-frame-pointer']
 subprocess.run(cmd,check=True,timeout=60)
 result=subprocess.run([str(exe)],check=True,capture_output=True,text=True,timeout=30)
 assert 'presentation exchange: old policy, EE/render transport and independent viewport verdict PASS' in result.stdout
 assert 'presented history exact old physical-slot lookup/overwrite/clear policy PASS' in result.stdout
