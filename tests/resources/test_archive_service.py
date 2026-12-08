"""Exercise the bound EE archive entry points against held-read completion controls."""

import os
from pathlib import Path
import re
import shlex
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import instrument_resource_units as resource
from game_source_bindings import ElfImage


def test_archive_service_at_actual_aot_entry(tmp_path):
    elf, generated = os.getenv('AT1_ELF'), os.getenv('AT1_GENERATED')
    if not elf or not generated:
        pytest.skip('set AT1_ELF and AT1_GENERATED to the original archive bindings')
    source = (Path(generated) / 'unit_0000.cpp').read_text()
    image = ElfImage(Path(elf).read_bytes())
    resource.validate_archive(source, image)
    (tmp_path / 'at1_pack_members.hpp').write_bytes(resource.packed_index(image))
    source = resource.instrument_packed_lookup(source)
    source = resource.instrument_archive(source)
    spans = ((0x10257c, 0x102598), (0x102610, 0x102748), (0x1027c8, 0x102ef8))
    body = ''.join(resource.block(source, lo, hi) for lo, hi in spans)
    labels = set(re.findall(r'^(L_[0-9A-F]+):', body, re.M))
    cases = [m[0] for m in re.finditer(r'case \d+u: goto (L_[0-9A-F]+);', source) if m[1] in labels]
    assert not (set(re.findall(r'goto (L_[0-9A-F]+);', body)) - labels)
    (tmp_path / 'archive_service_aot.inc').write_text('\n'.join([
        'void unit_0000(Cpu &c, std::uint32_t entry, std::uint32_t depth) {',
        'dispatch_entry: switch (entry) {', *cases,
        'default: throw std::runtime_error("unimplemented fixture archive dispatch");', '}', body, '}',
    ]))
    binary = tmp_path / 'archive-service'
    subprocess.run([
        *shlex.split(os.environ.get('CXX', 'clang++')), '-std=c++20', '-mavx2', '-pthread', '-O1',
        '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
        '-I' + str(tmp_path), '-I' + str(ROOT / 'native'),
        '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
        '-I' + str(ROOT / 'upstream/runtime/runtime/src'),
        '-I' + str(ROOT / 'upstream/runtime/engine/include'),
        ROOT / 'tests/resources/archive_service_cpu.cpp', ROOT / 'native/at1_archive_io.cpp', '-o', binary,
    ], check=True, timeout=100)
    offset, address, size = image.segments[0]
    segment = tmp_path / 'retail-segment'
    segment.write_bytes(image.data[offset:offset + size])
    subprocess.run([binary, segment, str(address)], check=True, timeout=30)
