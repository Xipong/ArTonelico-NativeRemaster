"""Compare native System numbers with the original type-20 packet producer.

Geometry, alignment, UVs, blend and persistent font state come from unchanged
retail AOT. Decimal formatting and already resident texture allocation are
controlled boundaries; no GPU, boot or whole-game acceptance is claimed.
"""
import json
import os
from pathlib import Path
import re
import subprocess
import sys

import pytest

from native_compilation_fixture import compilation
from native_fixture_build import NativeProgram, SECTIONS, WARNINGS
from test_native_system_page import consumer_unit

ROOT = Path(__file__).resolve().parents[2]


def test_original_system_number_packets_and_persistent_state(tmp_path):
    elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
    raw = os.environ.get('AT1_SYSTEM_MENU_GENERATED') or os.environ.get('AT1_GENERATED')
    if not raw or not elf.is_file():
        pytest.skip('exact private ELF and raw AOT required for the original numeric producer')
    sys.path.insert(0, str(ROOT / 'tools'))
    import instrument_ui_text_units as ui

    profile = ui.load_profile()
    image = profile.validate(elf.read_bytes())
    binding = ui.system_page_binding(profile, image)
    original = compilation('text', raw=raw, elf=elf).original
    spans = {
        '0003': [(0x10e6b8, 0x10e79c), (0x10ecdc, 0x10ed04)],
        '0004': [(0x112afc, 0x112b9c), (0x113700, 0x113784)],
        '0005': [(0x116588, 0x116690), (0x117648, 0x117864)],
        '0006': [(0x118240, 0x118250), (0x118fe4, 0x119060),
                 (0x119978, 0x11a3e0), (0x11a870, 0x11a91c),
                 (0x11b90c, 0x11baf0)],
        '00B4': [(0x3d25e8, 0x3d2680)],
        '00B5': [(0x3d4950, 0x3d49a8), (0x3d6c7c, 0x3d6e0c),
                 (0x3d7064, 0x3d71a0)],
    }
    sources = {unit: original[f'unit_{unit}.cpp'].decode() for unit in spans}
    callees = set()
    for unit, ranges in spans.items():
        for begin, end in ranges:
            text = sources[unit]
            body = text[text.index(f'L_{begin:08X}:\n'):text.index(f'L_{end:08X}:\n')]
            callees.update(re.findall(r'unit_([0-9A-F]{4})\(', body))
    header = '#include "ps2/generated.hpp"\n' + ui.system_page_prefix(binding)
    header += '\nnamespace gen { using namespace ps2;\n'
    header += 'void fixture_external(Cpu &, unsigned, unsigned, unsigned);\n'
    for unit in sorted(callees | spans.keys()):
        header += f'void unit_{unit}(Cpu &, std::uint32_t, std::uint32_t);\n'
    for unit in sorted(callees - spans.keys()):
        header += (f'void unit_{unit}(Cpu &c, std::uint32_t e, std::uint32_t d) '
                   f'{{ fixture_external(c, 0x{unit}u, e, d); }}\n')
    for unit, ranges in spans.items():
        header += consumer_unit(sources[unit], unit, ranges, instrument_list=False)
    header += '}\n'
    (tmp_path / 'system_numeric_original.hpp').write_text(header)
    program = NativeProgram(
        ('tests/ui/system_numeric_geometry_cpu.cpp',),
        includes=(tmp_path, 'tests', 'native', 'upstream/runtime/host',
                  'upstream/runtime/runtime/include', 'upstream/runtime/engine/include'),
        flags=('-O1', '-g', *WARNINGS, '-Wno-unused-label', '-Wno-attributes',
               *SECTIONS, '-pthread'),
        link=('-Wl,--gc-sections',), compiler='g++',
        sanitize_env='AT1_SYSTEM_MENU_SANITIZE', timeout=120,
    )
    binary = program.build(tmp_path / 'system-numeric-geometry', jobs=1)
    result = subprocess.run([binary, elf], capture_output=True, text=True, timeout=30,
                            env=os.environ | {'ASAN_OPTIONS': 'detect_leaks=0:halt_on_error=1'})
    assert result.returncode == 0, result.stdout + result.stderr
    report = json.loads(result.stdout)
    assert report['cases'] == 2 * 7 * 4 * 2 * 3
    assert report['original_glyphs'] > report['cases']
    assert report['original_packets_equal'] and report['persistent_state_equal']
    assert report['preparation_preserves_state'] and not report['gpu_executed']
    (tmp_path / 'system-numeric-geometry.json').write_text(result.stdout)
    if destination := os.environ.get('AGENT_OUT_DIR'):
        Path(destination, 'system-numeric-geometry.json').write_text(result.stdout)
    print(result.stdout, end='')
