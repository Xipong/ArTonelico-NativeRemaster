"""DATE/24-bit regression through production raster::draw and real swizzled VRAM.

Run with scripts/agent-storage; AT1_RUNTIME_ROOT and CXX may override source/compiler.
No game/SDL/audio/input/GPU is started by the mandatory CPU check.
"""
from pathlib import Path
import os
import shlex
import subprocess

PROJECT = Path(__file__).resolve().parents[1]
WORK = Path('/home/xipong/agent-work-main')
RUNTIME = Path(os.environ.get('AT1_RUNTIME_ROOT', WORK / 'builds/ArTonelicoNative/private/runtime-desktop-v2'))


def test_production_cpu_date24_color_depth_alpha_and_format_controls():
    obj = Path(os.environ['AGENT_OBJ_DIR'])
    binary = obj / 'gs-date24-cpu'
    flags = ['-std=c++20', '-O1', '-ffp-contract=off', '-ffunction-sections',
             '-fdata-sections', '-Wl,--gc-sections', '-pthread']
    if os.environ.get('AT1_DATE24_SANITIZE') == '1':
        flags += ['-fsanitize=address,undefined', '-fno-omit-frame-pointer', '-no-pie']
    cmd = [*shlex.split(os.environ.get('CXX', 'clang++')), *flags,
           '-I'+str(RUNTIME / 'runtime/src'), '-I'+str(RUNTIME / 'runtime/include'),
           str(PROJECT / 'tests/gs_date24_cpu.cpp'), '-o', str(binary)]
    proc = subprocess.run(cmd, capture_output=True, text=True, timeout=180)
    assert proc.returncode == 0, proc.stdout + proc.stderr
    env = {k: v for k, v in os.environ.items() if not k.startswith('PS2_')}
    proc = subprocess.run([str(binary)], capture_output=True, text=True, env=env, timeout=40)
    print(proc.stdout)
    assert proc.returncode == 0, proc.stdout + proc.stderr
    assert 'PRODUCTION_CPU_DATE cases=1040 mismatches=0' in proc.stdout
