"""Verify the shipped interpreter entries and native game-service continuations."""

import os
from pathlib import Path
import shlex
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import instrument_resource_units as hooks
from game_source_bindings import ElfImage


def test_native_event_executor(tmp_path):
    aot = os.environ.get('AT1_EVENT_AOT_UNIT')
    directory = os.environ.get('AT1_EVENT_RETAIL_DIR')
    if not aot or not directory:
        pytest.skip('set AT1_EVENT_AOT_UNIT and AT1_EVENT_RETAIL_DIR to the original inputs')
    elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
    source = Path(aot).read_text()
    hooks.validate_event_vm({hooks.EVENT_VM_OWNER: source.encode()}, ElfImage(elf.read_bytes()))
    active = hooks.instrument_event_vm(source)
    for start, end, _, _, _, _ in hooks.EVENT_EXECUTION_BODIES:
        span = hooks.block(active, start, end)
        assert 'ps2::at1_event_vm::run(c,' in span
        assert 'ld32' not in span and 'unit_00' not in span

    fixture = tmp_path / 'event-executor'
    engine = ROOT / 'upstream/runtime/engine'
    runtime = ROOT / 'upstream/runtime/runtime'
    subprocess.run([
        *shlex.split(os.environ.get('CXX', 'g++ -mavx2')), '-std=c++20', '-O1', '-g',
        '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
        *('-I' + str(path) for path in (ROOT / 'native', engine / 'include', runtime / 'include', runtime / 'src')),
        str(ROOT / 'tests/runtime/native_event_executor_cpu.cpp'),
        str(ROOT / 'native/at1_event_executor.cpp'), str(ROOT / 'native/at1_event_script.cpp'),
        str(engine / 'event.cpp'), '-o', str(fixture),
    ], check=True, timeout=120)
    subprocess.run([str(fixture), str(elf), directory], check=True, timeout=120,
                   env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
