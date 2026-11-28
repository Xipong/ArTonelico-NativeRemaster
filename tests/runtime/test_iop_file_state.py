"""Transactional production IOP descriptor restore, with the original state ABI."""
import os
from pathlib import Path
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[2]

def test_iop_file_state(tmp_path):
    runtime = ROOT / 'upstream/runtime/runtime'
    binary = tmp_path / 'iop-file-state'
    flags = ['-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror',
             '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections']
    if os.environ.get('AT1_FILE_IO_SANITIZE') == '1':
        flags += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                  '-fno-omit-frame-pointer', '-no-pie']
    subprocess.run([*shlex.split(os.environ.get('CXX', 'g++')), *flags,
                    '-I' + str(runtime / 'include'), '-I' + str(runtime / 'src'),
                    str(ROOT / 'tests/runtime/iop_file_state_cpu.cpp'),
                    str(runtime / 'src/iop/io.cpp'), '-o', str(binary)], check=True, timeout=180)
    subprocess.run([str(binary)], check=True, timeout=60)
