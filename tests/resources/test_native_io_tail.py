"""Run mounted read and IPU starvation/retry through the EE-only trace."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import re

import pytest
from native_fixture_build import run_native

from test_native_file_io import RUNTIME, compile_fixture, payload  # noqa: F401: pytest fixture


@pytest.fixture(scope='module')
def native_io_tail(tmp_path_factory):
    return compile_fixture(tmp_path_factory, 'native-io-tail', 'native_io_tail_cpu.cpp',
                           [RUNTIME.parent / 'core/runtime/src/ipu/ipu.cpp', RUNTIME.parent / 'core/runtime/src/ipu/idct.cpp'],
                           extra_flags=('-DPS2_IPU_OBSERVER_HEADER="at1_io_tail.hpp"',))


def trace(executable, layout, selection, mode='normal'):
    lines = run_native(executable, layout, mode, timeout=20, drop_prefixes=('PS2_',),
                       environment={'AT1_NATIVE_IO_TRACE': selection}).stderr.splitlines()
    return [line.removeprefix('[at1-native-io] ') for line in lines if line.startswith('[at1-native-io] ')]


def test_selection_and_exact_boundaries(native_io_tail, payload):
    _, layout, _ = payload
    lines = trace(native_io_tail, layout, '179:179,5476:5477')
    assert lines[0] == 'begin through_ee=5484 read_overflow=0'
    assert [line for line in lines if line.startswith('window ')] == [
        'window first=179 last=179', 'window first=5476 last=5477']
    read_lines = [line for line in lines if line.startswith('kind=disc-layout')]
    assert len(read_lines) == 2
    for expected_frame, line in zip((179, 5476), read_lines, strict=True):
        row = re.fullmatch(r'kind=disc-layout ee=(\d+) disc_byte=63488 bytes=2048 begin=(\d+) end=(\d+) member=', line)
        assert row is not None
        assert int(row[1]) == expected_frame and int(row[2]) <= int(row[3])
    decode, = [line for line in lines if line.startswith('kind=ipu-command')]
    assert re.fullmatch(r'kind=ipu-command ee=179 calls=2 starved=1 total_ns=\d+ begin=\d+ end=\d+ '
                        r'longest_begin=\d+ longest_end=\d+', decode)
    assert lines[-1] == 'end reads=2'


def test_overflow_and_disabled_or_invalid_selection(native_io_tail, payload):
    _, layout, _ = payload
    lines = trace(native_io_tail, layout, '179:179,5476:5477', 'overflow')
    assert lines[0] == 'begin through_ee=5484 read_overflow=1'
    assert sum(line.startswith('kind=disc-layout') for line in lines) == 256
    assert lines[-1] == 'end reads=256'
    for selection in ('', '179:195', '179:180,180:182', '179:179,', '1:1,2:2,3:3,4:4,5:5'):
        assert trace(native_io_tail, layout, selection) == []
