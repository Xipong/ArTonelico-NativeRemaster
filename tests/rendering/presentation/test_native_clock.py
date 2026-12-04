"""Real kernel state and replay readers after retiring per-title picture holds."""
import os
from pathlib import Path
import shlex
import subprocess

import pytest


@pytest.fixture(scope='module')
def clock_fixture(tmp_path_factory):
    root = Path(__file__).resolve().parents[3]
    runtime = root / 'upstream/runtime'
    executable = tmp_path_factory.mktemp('native-clock') / 'clock'
    sources = [root / 'tests/rendering/presentation/native_clock.cpp', root / 'tests/ee_hotload_stubs.cpp', root / 'native/at1_native_controller.cpp']
    sources += [runtime / f'runtime/src/{name}.cpp' for name in ('hw', 'system', 'dispatch', 'os', 'graphics_sync')]
    command = [*shlex.split(os.environ.get('CXX', 'clang++')), '-std=c++20', '-O0',
               '-ffunction-sections', '-fdata-sections', '-fsanitize=address,undefined',
               '-fno-sanitize-recover=all', '-no-pie', '-include', str(root / 'tests/ee_pending_gcc.hpp'),
               '-I' + str(runtime / 'host'), '-I' + str(runtime / 'runtime/include'), '-I' + str(root / 'native'),
               '-I' + str(runtime / 'runtime/src'), '-I' + str(runtime / 'engine/include'),
               *map(str, sources), '-Wl,--gc-sections', '-o', str(executable)]
    build = subprocess.run(command, capture_output=True, text=True, timeout=180)
    assert build.returncode == 0, build.stdout + build.stderr
    return executable


def run(executable, *arguments):
    env = {key: value for key, value in os.environ.items() if not key.startswith('PS2_')}
    env['ASAN_OPTIONS'] = 'detect_leaks=0:halt_on_error=1'
    result = subprocess.run([str(executable), *map(str, arguments)], env=env,
                            capture_output=True, text=True, timeout=30)
    assert result.returncode == 0, result.stdout + result.stderr
    return result


def test_kernel_state_roundtrip(clock_fixture):
    assert 'PASS native kernel state wire layout' in run(clock_fixture).stdout


@pytest.mark.parametrize('header', ['', 'pace 1\n', 'pace 0\n', 'pace 2\n', 'pace 4\n',
                                    'pace 8\n', 'pace 4294967295\n', 'pace\t1\n',
                                    'pace\t2\n', 'pace\n', 'pace invalid\n'])
def test_replay_rejects_retired_pacing(clock_fixture, tmp_path, header):
    recording = tmp_path / 'inputs.txt'
    recording.write_text('ps2-inputs 1\n' + header + 'p1 0 0 128 128 128 128 0 0 1\ne 1\n')
    accepted = not header
    result = run(clock_fixture, 'accept' if accepted else 'reject', recording)
    assert ('contains retired replay pacing' in result.stderr) != accepted
