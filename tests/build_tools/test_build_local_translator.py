"""Linux translator CLI contract, exercised with a small real Ninja build."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys

import pytest


LAUNCHER = Path(__file__).resolve().parents[2] / 'tools/build_local_translator.py'


@pytest.mark.skipif(sys.platform != 'linux', reason='the local translator launcher targets Linux/WSL')
def test_local_translator_reuses_objects_and_keeps_previous_output(tmp_path):
    for tool in ('git', 'clang++', 'cmake', 'ninja'):
        if not shutil.which(tool):
            pytest.skip(f'{tool} is required for the local translator integration test')

    runtime = tmp_path / 'first checkout' / 'runtime'
    runtime.mkdir(parents=True)
    subprocess.run(['git', 'init', '-q', str(runtime.parent)], check=True)
    (runtime / 'CMakeLists.txt').write_text('''cmake_minimum_required(VERSION 3.20)
project(translator_fixture CXX)
add_executable(eerecomp main.cpp other.cpp)
add_custom_target(not_translator ALL COMMAND ${CMAKE_COMMAND} -E false)
''')
    (runtime / 'main.cpp').write_text('''#include <iostream>
#include "value.hpp"
int other();
int main() { std::cout << VALUE + other() << '\\n'; }
''')
    (runtime / 'other.cpp').write_text('int other() { return 2; }\n')
    (runtime / 'value.hpp').write_text('#define VALUE 3\n')
    (runtime / '.gitignore').write_text('/ignored/\n')
    (runtime / 'ignored').mkdir()
    (runtime / 'ignored' / 'not-source').symlink_to(tmp_path / 'missing')
    cache = tmp_path / 'persistent cache'
    clang = shutil.which('clang++')
    assert clang is not None
    cxx = tmp_path / 'clang++-shim'
    shim = f'#!/bin/sh\nexec {shlex.quote(clang)} "$@"\n'
    cxx.write_text(shim)
    cxx.chmod(0o755)

    def build():
        return subprocess.run([sys.executable, str(LAUNCHER), '--runtime', str(runtime),
                               '--cache-dir', str(cache), '--cxx', str(cxx), '--jobs', '1'],
                              env={**os.environ, 'AGENT_RUN_DIR': str(runtime.parent)},
                              capture_output=True, text=True, cwd=tmp_path, timeout=60)

    def output(result):
        assert result.returncode == 0, result.stderr
        path = Path(result.stdout.rstrip('\n'))
        assert result.stdout == str(path) + '\n'
        assert path.is_absolute() and path.is_relative_to(cache) and os.access(path, os.X_OK)
        assert path.name == 'eerecomp'
        assert not path.stat().st_mode & 0o222
        return path

    def object_stamps():
        return {p.name: p.stat().st_mtime_ns for p in cache.rglob('*.cpp.o')}

    cold = output(build())
    assert subprocess.check_output([cold], text=True) == '5\n'
    cold_stamps = object_stamps()
    assert set(cold_stamps) == {'main.cpp.o', 'other.cpp.o'}
    assert list(cache.rglob('not-source')) == []
    cold_stamp = cold.stat().st_mtime_ns

    moved = tmp_path / 'second checkout'
    runtime.parent.rename(moved)
    runtime = moved / runtime.name
    warm = build()
    assert output(warm) == cold
    assert 'ninja: no work to do.' in warm.stderr
    assert object_stamps() == cold_stamps
    assert cold.stat().st_mtime_ns == cold_stamp

    header = runtime / 'value.hpp'
    header.write_text('#define VALUE 9\n')
    os.utime(header, ns=(1, 1))
    changed = output(build())
    assert changed != cold
    assert subprocess.check_output([changed], text=True) == '11\n'
    assert subprocess.check_output([cold], text=True) == '5\n'
    rebuilt = object_stamps()
    assert rebuilt['main.cpp.o'] > cold_stamps['main.cpp.o']
    assert rebuilt['other.cpp.o'] == cold_stamps['other.cpp.o']

    header.write_text('#error deliberate failed build\n')
    failed = build()
    assert failed.returncode != 0
    assert failed.stdout == ''
    assert 'deliberate failed build' in failed.stderr
    assert subprocess.check_output([changed], text=True) == '11\n'

    # The same command, underlying clang and version with different shim bytes
    # must not reuse the previous compiler workspace.
    header.write_text('#define VALUE 9\n')
    cxx.write_text(shim + '# changed launcher bytes\n')
    new_compiler = output(build())
    assert not new_compiler.is_relative_to(changed.parents[2])
    assert subprocess.check_output([new_compiler], text=True) == '11\n'


@pytest.mark.skipif(sys.platform != 'linux', reason='the local translator launcher targets Linux/WSL')
def test_local_translator_refuses_unavailable_compiler_without_printing_a_path(tmp_path):
    result = subprocess.run([sys.executable, str(LAUNCHER), '--cxx', str(tmp_path / 'missing')],
                            capture_output=True, text=True, timeout=15)
    assert result.returncode != 0
    assert result.stdout == ''
    assert 'executable not found' in result.stderr and '--cxx' in result.stderr
