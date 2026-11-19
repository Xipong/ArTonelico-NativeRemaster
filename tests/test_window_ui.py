"""Modern logical UI ownership, exact source frames and native present receipts."""
from pathlib import Path
import os
import shlex
import subprocess

ROOT=Path(__file__).resolve().parents[1]

def test_window_ui_cpu(tmp_path):
    binary=tmp_path/'window-ui'
    subprocess.run([*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-g',
                    '-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=all',
                    '-no-pie','-I'+str(ROOT/'native'),str(ROOT/'tests/window_ui_cpu.cpp'),'-o',str(binary)],check=True,timeout=90)
    subprocess.run([str(binary)],check=True,timeout=30,
                   env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))

def test_window_ui_mirror():
    assert (ROOT/'native/at1_window_ui.hpp').read_bytes()==(ROOT/'upstream/runtime/runtime/include/at1_window_ui.hpp').read_bytes()
