"""Source surface selection retains exact owners across draws and state restore."""
import os
from pathlib import Path
import shlex
import subprocess

ROOT=Path(__file__).resolve().parents[3]


def test_surface_source_restore(tmp_path):
    binary=tmp_path/'surface-source'
    subprocess.run([*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-Wall','-Wextra','-Werror',
        '-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),
        str(Path(__file__).with_name('surface_source_cpu.cpp')),'-o',str(binary)],check=True)
    subprocess.run([str(binary)],check=True)
