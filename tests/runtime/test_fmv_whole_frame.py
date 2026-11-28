"""Run ready-frame admission and typed material handoff without retail media/WGPU."""
import os
from pathlib import Path
import subprocess


def test_fmv_whole_frame_cpu(tmp_path):
    tests = Path(__file__).resolve().parents[1]
    runtime = tests.parent / 'upstream/runtime/runtime'
    exe = tmp_path / 'fmv-cpu'
    subprocess.run([os.environ.get('CXX','c++'),'-std=c++20','-O2','-Wall','-Wextra','-Werror',
                    '-I'+str(tests.parent/'native'),'-I'+str(runtime/'include'),'-I'+str(runtime/'src'),
                    str(tests/'fmv_whole_frame_cpu.cpp'),'-o',str(exe)],check=True,timeout=60)
    subprocess.run([str(exe)],check=True,timeout=15)
