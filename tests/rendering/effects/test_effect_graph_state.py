"""A restored private graph skips its remaining source geometry exactly once."""
import os
from pathlib import Path
import shlex
import subprocess

ROOT=Path(__file__).resolve().parents[3]


def test_effect_graph_continuation_restore(tmp_path):
    binary=tmp_path/'effect-graph-state'
    subprocess.run([*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-Wall','-Wextra','-Werror',
        '-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),
        '-I'+str(ROOT/'upstream/runtime/engine/include'),
        str(Path(__file__).with_name('effect_graph_state_cpu.cpp')),'-o',str(binary)],check=True)
    subprocess.run([str(binary)],check=True)
