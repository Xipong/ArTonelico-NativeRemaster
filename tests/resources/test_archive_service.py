"""Exercise the bound EE archive entry points against held-read completion controls."""

import os
from pathlib import Path
import re
import sys

import pytest
from native_fixture_build import NativeProgram, SANITIZERS, run_native

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
from aot_slices import block
from native_compilation_fixture import compilation
from game_source_bindings import ElfImage


def archive_program(source, *includes, timeout=120):
    return NativeProgram(
        (source, 'native/at1_archive_io.cpp'),
        includes=(*includes, 'native', 'upstream/runtime/runtime/include', 'upstream/runtime/runtime/src',
                  'upstream/runtime/engine/include'),
        flags=('-O1', '-mavx2', '-pthread', *SANITIZERS),
        compiler='clang++', timeout=timeout,
    )


test_archive_warm_worker_and_demand_publication = archive_program(
    'tests/resources/archive_warm_service_cpu.cpp',
).test()


def test_archive_service_at_actual_aot_entry(tmp_path):
    elf, generated = os.getenv('AT1_ELF'), os.getenv('AT1_GENERATED')
    if not elf or not generated:
        pytest.skip('set AT1_ELF and AT1_GENERATED to the original archive bindings')
    product = compilation('resource', raw=Path(generated), elf=Path(elf))
    source = product.files['unit_0000.cpp'].decode()
    image = ElfImage(Path(elf).read_bytes())
    (tmp_path / 'at1_pack_members.hpp').write_bytes(product.files['at1_pack_members.hpp'])
    spans = ((0x10257c, 0x102598), (0x102610, 0x102748), (0x1027c8, 0x102ef8))
    body = ''.join(block(source, lo, hi) for lo, hi in spans)
    labels = set(re.findall(r'^(L_[0-9A-F]+):', body, re.M))
    cases = [m[0] for m in re.finditer(r'case \d+u: goto (L_[0-9A-F]+);', source) if m[1] in labels]
    assert not (set(re.findall(r'goto (L_[0-9A-F]+);', body)) - labels)
    (tmp_path / 'archive_service_aot.inc').write_text('\n'.join([
        'void unit_0000(Cpu &c, std::uint32_t entry, std::uint32_t depth) {',
        'dispatch_entry: switch (entry) {', *cases,
        'default: throw std::runtime_error("unimplemented fixture archive dispatch");', '}', body, '}',
    ]))
    program = archive_program('tests/resources/archive_service_cpu.cpp', tmp_path, timeout=100)
    binary = program.build(tmp_path / 'archive-service')
    offset, address, size = image.segments[0]
    segment = tmp_path / 'retail-segment'
    segment.write_bytes(image.data[offset:offset + size])
    run_native(binary, segment, address)
