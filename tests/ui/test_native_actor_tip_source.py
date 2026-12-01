"""Actor layout publishes one completed native tip under its exact source owner."""
from pathlib import Path
import os
import shlex
import subprocess
ROOT=Path(__file__).resolve().parents[2]
def test_native_actor_tip_source(tmp_path):
    binary=tmp_path/'actor-tip'
    subprocess.run([*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-g',
        '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
        '-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),
        str(ROOT/'tests/ui/native_actor_tip_source_cpu.cpp'),'-o',str(binary)],check=True,timeout=60)
    subprocess.run([str(binary)],check=True,env=os.environ|{'ASAN_OPTIONS':'detect_leaks=0'},timeout=30)
