"""Differential tests for the real Event initialization AOT continuations."""

import os
from pathlib import Path
import sys

import pytest

from native_fixture_build import NativeProgram, ROOT, SANITIZERS, run_native
sys.path.insert(0, str(ROOT / 'tools'))
from native_compilation_fixture import compilation, assert_raw_mutations_rejected
from aot_slices import block

EVENT_OWNER = 'unit_0025.cpp'
INITIALIZERS = ((0x194fd0, 0x195040, 'substitute_variables'),
                (0x195040, 0x195104, 'link_labels'))


def test_event_vm_actual_source(tmp_path):
    unit = os.environ.get('AT1_EVENT_AOT_UNIT')
    directory = os.environ.get('AT1_EVENT_RETAIL_DIR')
    if not unit or not directory:
        pytest.skip('set AT1_EVENT_AOT_UNIT and AT1_EVENT_RETAIL_DIR to the original inputs')
    elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
    product = compilation('resource', raw=Path(unit).parent, elf=elf)
    original = product.original[EVENT_OWNER].decode()
    instrumented = product.files[EVENT_OWNER].decode()
    assert_raw_mutations_rejected(tmp_path, [(EVENT_OWNER, product.files[EVENT_OWNER])],
                                  raw=Path(unit).parent, elf=elf)
    generated = ''
    for code, label in ((original, 'retail'), (instrumented, 'native')):
        for start, end, name in INITIALIZERS:
            body = block(code, start, end)
            generated += f'void {label}_{name}(Cpu &c) {{\n' + body + '}\n'
    (tmp_path / 'at1_event_vm_aot.inc').write_text(generated)
    fixture = NativeProgram(
        sources=('tests/runtime/native_event_vm_cpu.cpp', 'native/at1_event_script.cpp',
                 'upstream/runtime/engine/event.cpp'),
        includes=(tmp_path, 'native', 'upstream/runtime/engine/include', 'upstream/runtime/runtime/include'),
        compiler='g++ -mavx2', flags=('-O1', '-g', *SANITIZERS),
    ).build(tmp_path / 'event-vm')
    run_native(fixture, elf, directory, timeout=120,
               environment={'ASAN_OPTIONS': 'detect_leaks=0:halt_on_error=1'})
