"""Wheel-only early consumer preserves the existing click/cancel FIFO."""
from pathlib import Path
import os,shlex,shutil,subprocess
import pytest
ROOT=Path(__file__).resolve().parents[2]
def test_scroll_only_queue(tmp_path):
 cxx=os.environ.get('CXX') or shutil.which('c++')
 if not cxx:pytest.skip('C++20 compiler unavailable')
 exe=tmp_path/'ring-scroll-transport'
 flags=['-fsanitize=address,undefined','-fno-sanitize-recover=all'] if os.environ.get('AT1_SYSTEM_MENU_SANITIZE')=='1' else []
 p=subprocess.run([*shlex.split(cxx),'-std=c++20','-Wall','-Wextra','-Werror',*flags,'-I'+str(ROOT/'upstream/runtime/host'),str(ROOT/'tests/input/battle_ring_scroll_transport.cpp'),'-o',str(exe)],capture_output=True,text=True,timeout=60)
 assert p.returncode==0,p.stdout+p.stderr
 p=subprocess.run([str(exe)],capture_output=True,text=True,timeout=20)
 assert p.returncode==0,p.stdout+p.stderr
