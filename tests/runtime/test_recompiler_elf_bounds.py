"""Static ELF parsing and C++/Python code-window capture stay inside RAM slots."""
import sys
import os
from pathlib import Path
import shlex
import shutil
import subprocess


def test_recompiler_elf_bounds(tmp_path):
    project = Path(__file__).resolve().parents[2]
    runtime = Path(os.environ.get('AT1_RUNTIME', project / 'upstream/runtime'))
    compiler = shlex.split(os.environ.get('CXX') or shutil.which('c++') or '')
    assert compiler
    exe = tmp_path / 'elf-bounds'
    flags = ['-fsanitize=address,undefined', '-fno-sanitize-recover=all'] if os.environ.get('AT1_ELF_SANITIZE') else []
    subprocess.run([*compiler, '-std=c++20', '-O1', *flags,
                    '-I' + str(runtime / 'recomp'), '-I' + str(runtime / 'runtime/include'),
                    str(project / 'tests/runtime/recompiler_elf_bounds.cpp'), str(runtime / 'recomp/elf.cpp'),
                    '-o', str(exe)],
                   check=True, capture_output=True, text=True, timeout=180)
    fixture = tmp_path / 'bounded.elf'
    result = subprocess.run([str(exe), str(fixture)], capture_output=True, text=True, timeout=60)
    assert result.returncode == 0, result.stdout + result.stderr
    assert 'recompiler ELF bounds: 0 failed' in result.stdout
    windows = subprocess.check_output(
        [sys.executable, runtime / 'scripts/windows.py', 'list', fixture], text=True)
    assert [tuple(int(word, 16) for word in line.split()) for line in windows.splitlines()] == [
        (0x1E00000, 0x4000), (0x1E04000, 0x4000)]
