"""Differential tests for the real Event initialization AOT continuations."""

import os
from pathlib import Path
import shlex
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[2]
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
