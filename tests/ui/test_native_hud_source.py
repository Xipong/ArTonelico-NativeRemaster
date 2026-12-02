"""HUD ownership and input geometry travel with completed native source draws.

Actual retail producer arithmetic is covered by the UI/font AOT differential
fixtures. This test exercises the production ownership observers and native
scopes under controlled caller/list memory, without scratch packet witnesses.
"""
from pathlib import Path
import os
import shlex
import subprocess
ROOT=Path(__file__).resolve().parents[2]
def test_native_hud_source(tmp_path):
    binary=tmp_path/'native-hud-source'
    subprocess.run([*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-g',
        '-Wall','-Wextra','-Werror','-Wno-misleading-indentation',
        '-ffunction-sections','-fdata-sections','-Wl,--gc-sections','-pthread',
        '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
        '-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),
        '-I'+str(ROOT/'upstream/runtime/engine/include'),
        str(ROOT/'tests/ui/native_hud_source_cpu.cpp'),str(ROOT/'native/at1_widescreen.cpp'),
        '-o',str(binary)],check=True,timeout=120)
    subprocess.run([str(binary)],check=True,env=os.environ|{'ASAN_OPTIONS':'detect_leaks=0'},timeout=90)
