"""Differential tests for the real Event initialization AOT continuations."""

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


def test_event_vm_actual_source(tmp_path):
    unit = os.environ.get('AT1_EVENT_AOT_UNIT')
    directory = os.environ.get('AT1_EVENT_RETAIL_DIR')
    if not unit or not directory:
        pytest.skip('set AT1_EVENT_AOT_UNIT and AT1_EVENT_RETAIL_DIR to the original inputs')
    elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
    image = ElfImage(elf.read_bytes())
    original = Path(unit).read_text()
    source = {hooks.EVENT_VM_OWNER: original.encode()}
    hooks.validate_event_vm(source, image)
    instrumented = hooks.instrument_event_vm(original)
    with pytest.raises(ValueError, match='duplicate'):
        hooks.instrument_event_vm(instrumented)
    generated = ''
    for code, label in ((original, 'retail'), (instrumented, 'native')):
        for start, end, _, name, _, _ in hooks.EVENT_VM_BODIES:
            body = code[code.index(f'L_{start:08X}:\n'):code.index(f'L_{end:08X}:\n')]
            body = body.replace('ps2::at1_event_vm::', 'instrumented_')
            generated += f'void {label}_{name}(Cpu &c) {{\n' + body + '}\n'
    (tmp_path / 'at1_event_vm_aot.inc').write_text(generated)
    fixture = tmp_path / 'event-vm'
    engine = ROOT / 'upstream/runtime/engine'
    subprocess.run([
        *shlex.split(os.environ.get('CXX', 'g++ -mavx2')), '-std=c++20', '-O1', '-g',
        '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
        '-I' + str(tmp_path), '-I' + str(ROOT / 'native'), '-I' + str(engine / 'include'),
        '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
        str(ROOT / 'tests/runtime/native_event_vm_cpu.cpp'), str(ROOT / 'native/at1_event_script.cpp'),
        str(engine / 'event.cpp'), '-o', str(fixture),
    ], check=True, timeout=120)
    subprocess.run([str(fixture), str(elf), directory], check=True, timeout=120,
                   env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
