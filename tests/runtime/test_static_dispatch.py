"""Production dispatcher resolves only the offline AOT inventory."""
import os
from pathlib import Path
import shlex
import subprocess


def test_static_dispatch(tmp_path):
    project = Path(__file__).resolve().parents[2]
    runtime = project / 'upstream/runtime/runtime'
    executable = tmp_path / 'static-dispatch'
    subprocess.run([
        *shlex.split(os.environ.get('CXX', 'clang++')), '-std=c++20', '-O1',
        '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
        '-fno-sanitize-recover=all', '-no-pie',
        '-I' + str(runtime / 'include'), '-I' + str(project / 'native'),
        '-I' + str(runtime / 'src'),
        str(project / 'tests/static_dispatch_cpu.cpp'),
        str(runtime / 'src/dispatch.cpp'), '-o', str(executable),
    ], check=True, timeout=90)
    result = subprocess.run([str(executable)], text=True, capture_output=True, timeout=15,
                            env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
    assert result.returncode == 0, result.stdout + result.stderr
    assert 'PASS static AOT entries' in result.stdout
