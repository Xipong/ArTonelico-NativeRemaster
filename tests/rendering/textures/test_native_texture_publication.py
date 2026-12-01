"""A source consumer observes only successful native image publication."""
import os
from pathlib import Path
import shlex
import subprocess

ROOT=Path(__file__).resolve().parents[3]


def test_native_texture_publication(tmp_path):
    binary=tmp_path/'texture-publication'
    subprocess.run([*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1',
        '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
        '-I'+str(ROOT/'upstream/runtime/runtime/include'),
        str(Path(__file__).with_name('native_texture_publication_cpu.cpp')),
        '-o',str(binary)],check=True,timeout=90)
    subprocess.run([str(binary)],check=True,timeout=15)
