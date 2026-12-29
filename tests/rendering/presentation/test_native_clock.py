"""Real kernel state and replay readers after retiring per-title picture holds."""
from pathlib import Path

import pytest

from native_fixture_build import NativeProgram, ROOT, SANITIZERS, SECTIONS, run_native, runtime_core

RUNTIME = Path('upstream/runtime')
clock_fixture = NativeProgram(
    (Path(__file__).with_name('native_clock.cpp'), 'tests/ee_hotload_stubs.cpp', 'native/at1_native_controller.cpp',
     *(RUNTIME / f'runtime/src/{name}.cpp' for name in ('system', 'graphics_sync')),
     *(runtime_core() / f'runtime/src/{name}.cpp' for name in ('ee/hw', 'dispatch', 'os', 'ee_interrupts'))),
    includes=(RUNTIME / 'host', RUNTIME / 'runtime/include', 'native', RUNTIME / 'runtime/src', RUNTIME / 'engine/include'),
    flags=('-O0', *SECTIONS, *SANITIZERS, '-include', ROOT / 'tests/ee_pending_gcc.hpp'),
    compiler='clang++', link=('-Wl,--gc-sections',), timeout=180,
).fixture()


def run(executable, *arguments):
    return run_native(executable, *arguments, drop_prefixes=('PS2_',),
                      environment={'ASAN_OPTIONS': 'detect_leaks=0:halt_on_error=1'})


def test_kernel_state_roundtrip(clock_fixture):
    assert 'PASS native kernel state wire layout' in run(clock_fixture).stdout


@pytest.mark.parametrize('header', ['', 'pace 1\n', 'pace 0\n', 'pace 2\n', 'pace 4\n',
                                    'pace 8\n', 'pace 4294967295\n', 'pace\t1\n',
                                    'pace\t2\n', 'pace\n', 'pace invalid\n'])
def test_replay_rejects_retired_pacing(clock_fixture, tmp_path, header):
    recording = tmp_path / 'inputs.txt'
    recording.write_text('ps2-inputs 2\ncheck-every 15 slices 64\n' + header + 'p1 1 0000 128 128 128 128 0 0 1 255 255\ne 1\n')
    accepted = not header
    result = run(clock_fixture, 'accept' if accepted else 'reject', recording)
    assert ('is not a recording of this program' in result.stderr) != accepted

@pytest.mark.parametrize('version,header,accepted', [
    ('2', 'check-every 15 slices 64', True),
    ('1', 'check-every 15 slices 64', False),
    ('10', 'check-every 15 slices 64', False),
    ('2', 'check-every 15 slices 32', False),
    ('2', 'check-every 60 slices 64', False),
    ('2', '', False),
])
def test_checkpoint_schema(clock_fixture, tmp_path, version, header, accepted):
    recording = tmp_path / 'inputs.txt'
    recording.write_bytes((f'ps2-inputs {version}\r\n{header}\r\n'
                           'p1 1 0000 128 128 128 128 0 0 1 255 255\r\nh 15 aabbccdd\r\ne 15\r\n').encode())
    run(clock_fixture, 'accept' if accepted else 'reject', recording)


@pytest.mark.parametrize('waits,accepted', [
    ('io-wait 1 1\nio-wait 2 3', True),
    ('io-wait 0 2', False),
    ('io-wait 3 2', False),
    ('io-wait 1 2\nio-wait 2 3', False),
    ('io-wait 1 -1', False),
    ('io-wait 2 18446744073709551616', False),
    ('io-wait 1 2 trailing', False),
])
def test_replay_read_poll_ranges(clock_fixture, tmp_path, waits, accepted):
    recording = tmp_path / 'reads.inputs'
    recording.write_text(f'ps2-inputs 2\ncheck-every 15 slices 64\n{waits}\np1 1 0000 128 128 128 128 0 0 1 255 255\ne 1\n')
    run(clock_fixture, 'accept' if accepted else 'reject', recording)
