"""Production IOP read bounds and transactional descriptor restore."""
import os
from pathlib import Path
import shlex
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[2]


@pytest.mark.parametrize("case", [
    pytest.param("read_bound", id="read-bound"),
    pytest.param("file_state", id="file-state"),
])
def test_iop_file_io(tmp_path, case):
    runtime = ROOT / 'upstream/runtime/runtime'
    binary = tmp_path / ('iop-' + case.replace('_', '-'))
    flags = ['-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror',
             '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections']
    if os.environ.get('AT1_FILE_IO_SANITIZE') == '1':
        flags += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                  '-fno-omit-frame-pointer', '-no-pie']
    subprocess.run([*shlex.split(os.environ.get('CXX', 'g++')), *flags,
                    '-I' + str(runtime / 'include'), '-I' + str(runtime / 'src'),
                    str(ROOT / f'tests/runtime/iop_{case}_cpu.cpp'),
                    str(runtime / 'src/iop/io.cpp'), '-o', str(binary)], check=True, timeout=180)
    subprocess.run([str(binary)], check=True, timeout=60)
