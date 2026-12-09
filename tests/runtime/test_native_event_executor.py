"""Verify the shipped interpreter entries and native game-service continuations."""

import os
from pathlib import Path
import re
import shlex
import struct
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import instrument_resource_units as hooks
from game_source_bindings import ElfImage
import instrument_event_waits as waits


def verify_unused_loader(image):
    low, high = 0x195BF8, 0x195CE8
    assert waits.sha(image.read(low, high - low)) == '084041531620806fe7cbf194f13c05d758c59a77143f81243ec20c465498b088'
    for offset, base, size in image.segments:
        words = struct.iter_unpack('<I', memoryview(image.data)[offset:offset + (size & ~3)])
        for i, (word,) in enumerate(words):
            pc = base + 4 * i
            if low <= pc < high:
                continue
            opcode = word >> 26
            assert not (low <= word < high and word % 4 == 0)
            if opcode in (2, 3):
                assert not low <= (word & 0x3FFFFFF) * 4 < high
            branch = opcode in (1, 4, 5, 6, 7, 0x14, 0x15, 0x16, 0x17)
            cop_branch = opcode in (0x10, 0x11, 0x12) and (word >> 21) & 31 == 8
            if pc < 0x3F0000 and (branch or cop_branch):
                delta = (word & 0xFFFF) - (0x10000 if word & 0x8000 else 0)
                assert not low <= pc + 4 + 4 * delta < high


@pytest.fixture(scope="module")
def executor(tmp_path_factory):
    tmp_path = tmp_path_factory.mktemp("event-executor")
    aot = os.environ.get('AT1_EVENT_AOT_UNIT')
    if not aot and os.environ.get('AT1_GENERATED'):
        aot = Path(os.environ['AT1_GENERATED']) / hooks.EVENT_VM_OWNER
    if not aot:
        pytest.skip('set AT1_EVENT_AOT_UNIT or AT1_GENERATED to the original AOT')
    elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
    source = Path(aot).read_text()
    image = ElfImage(elf.read_bytes())
    hooks.validate_event_vm({hooks.EVENT_VM_OWNER: source.encode()}, image)
    units = {name: (Path(aot).parent / name).read_bytes() for name in waits.SPANS}
    waits.validate(units, image)
    verify_unused_loader(image)
    active = hooks.instrument_event_vm(source)
    entries = [start for start, *_ in hooks.EVENT_EXECUTION_BODIES] + [hooks.EVENT_EXECUTION_RESUME[0]]
    dispatch = ''.join(f'case {pc:#x}: goto L_{pc:08X};\n' for pc in entries)
    bodies = ''.join(hooks.block(active, start, end) for start, end, *_ in hooks.EVENT_EXECUTION_BODIES)
    (tmp_path / 'event_executor_entries.inc').write_text(
        'void execute_event(Cpu &c, unsigned pc, unsigned depth) {\nswitch (pc) {\n' + dispatch +
        'default: throw std::logic_error("unexpected event entry");\n}\n' + bodies + '}\n')

    retail = {name: bytes_.decode() for name, bytes_ in units.items()}
    world = hooks.block(retail['unit_0022.cpp'], 0x18B828, 0x18BDD0)
    material_unit = (Path(aot).parent / 'unit_000C.cpp').read_text()
    overlay = hooks.block(hooks.instrument_scene_fade(material_unit, image), 0x130E74, 0x13129C)
    waiter = hooks.block(retail['unit_0023.cpp'], 0x18C110, 0x18C428)
    predicates = (hooks.block(retail['unit_0026.cpp'], 0x1988BC, 0x1988CC) +
                  hooks.block(retail['unit_0026.cpp'], 0x19A4EC, 0x19A524))
    actor_motion = hooks.block(retail['unit_002D.cpp'], 0x1B447C, 0x1B44D8)
    dispatch = 'switch (c.r[15].w[0]) { '
    targets = {image.u32(0xa09cac + 4*i) for i in range(18)}
    dispatch += ''.join(f'case {pc:#x}: goto L_{pc:08X}; ' for pc in sorted(targets))
    dispatch += 'default: throw std::runtime_error("unknown source wait case"); }'
    waiter, found = re.subn(r'\{ const std::uint32_t t = c.r\[15\].w\[0\];  c.pc = t; .*?return dispatch\(c, 0u, depth\); \}',
                           dispatch, waiter)
    assert found == 1
    invokes = re.compile(
        r'if \(depth < kMaxDepth\) unit_\w+\(c, \d+u, depth \+ 1u\); '
        r'else \{ c.pc = (0x[0-9A-F]+u); return; \}')
    entries = (0x18B828, 0x18C110, 0x130E74, 0x130ECC, 0x130F18, 0x130FD4, 0x1311E0, 0x131220,
               0x1988BC, 0x19A4EC)
    body = '#include "at1_scene_fade.hpp"\n'
    for flavor, text, addresses in (
        ('retail_wait', world + overlay + waiter + predicates + actor_motion, (*entries, 0x1B447C)),
        ('native_world', waits.advance_overlays(world + 'L_0018BDD0:\n').removesuffix('L_0018BDD0:\n'), (0x18B828,)),
    ):
        body += f'namespace {flavor} {{ using namespace ps2; void run(Cpu& c) {{ switch(c.pc) {{\n'
        body += ''.join(f'case {pc:#x}: goto L_{pc:08X};\n' for pc in addresses)
        body += 'default: read_oracle_service(c); return;\n}\n'
        body += invokes.sub(r'c.pc = \1; run(c);', text) + '}\n}\n'
    (tmp_path / 'event_wait_oracle.inc').write_text(body)

    fixture = tmp_path / 'event-executor'
    engine = ROOT / 'upstream/runtime/engine'
    runtime = ROOT / 'upstream/runtime/runtime'
    subprocess.run([
        *shlex.split(os.environ.get('CXX', 'g++ -mavx2')), '-std=c++20', '-O1', '-g',
        '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
        '-Wno-unused-label', '-I' + str(tmp_path),
        *('-I' + str(path) for path in (ROOT / 'native', engine / 'include', runtime / 'include', runtime / 'src')),
        str(ROOT / 'tests/runtime/native_event_executor_cpu.cpp'),
        str(ROOT / 'native/at1_event_executor.cpp'), str(ROOT / 'native/at1_event_script.cpp'),
        str(engine / 'event.cpp'), '-o', str(fixture),
    ], check=True, timeout=120)
    return [str(fixture), str(elf)]


def test_native_event_executor_embedded(executor):
    subprocess.run([*executor, '--embedded'], check=True, timeout=120,
                   env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))


def test_native_event_executor(executor):
    directory = os.environ.get('AT1_EVENT_RETAIL_DIR')
    if not directory:
        pytest.skip('set AT1_EVENT_RETAIL_DIR to the original 976 EVD files')
    subprocess.run([*executor, directory], check=True, timeout=120,
                   env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
