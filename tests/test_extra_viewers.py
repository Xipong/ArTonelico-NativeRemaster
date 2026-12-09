"""Run the retail Extra viewer dispatch and draw handlers against their original menu tables."""
from pathlib import Path
import hashlib
import os
import re
import shlex
import shutil
import subprocess

import pytest

from retail_test_inputs import private_path


CASES = (
    ("gallery_source", (
        ("gallery_map", 0x2d7128, 0x2d7250),
        ("gallery_update", 0x2d7424, 0x2d75f4),
        ("gallery_draw", 0x2d7340, 0x2d73e0),
    ), (0x896b70, 60*12), "Gallery source PASS"),
    ("grathnode_source", (
        ("grath_init", 0x2d658c, 0x2d6620),
        ("grath_activate", 0x2d66b4, 0x2d66f0),
        ("grath_update", 0x2d66f0, 0x2d685c),
        ("grath_draw", 0x2d663c, 0x2d66b4),
    ), None, "Grathnode source PASS"),
    ("reyvateil_source", (
        ("reyv_initialize", 0x2d4c8c, 0x2d4dec),
        ("reyv_update", 0x2d4dec, 0x2d4f18),
    ), (0x6f2028, 32), "Reyvateil source PASS"),
    ("reyvateil_child_source", (
        ("child_initialize", 0x2d4f18, 0x2d4fe8),
        ("child_update", 0x2d4fe8, 0x2d5110),
    ), (0xa3ad50, 12), "Reyvateil child source PASS"),
    ("reyvateil_deeper_source", (
        ("stage2_update", 0x2d51dc, 0x2d5280),
        ("stage4_initialize", 0x2d55bc, 0x2d5668),
        ("stage4_update", 0x2d5668, 0x2d56bc),
        ("stage5_update", 0x2d58a8, 0x2d5984),
    ), None, "Reyvateil deeper source PASS"),
    ("reyvateil_draw", (
        ("reyv_draw", 0x2d4928, 0x2d4b7c),
    ), None, "Reyvateil draw PASS"),
)
TESTS = Path(__file__).parent


def handlers(source, spans):
    functions = []
    for name, lo, hi in spans:
        start, end = f'L_{lo:08X}:', f'L_{hi:08X}:'
        assert source.count(start) == source.count(end) == 1
        body = source.split(start, 1)[1].split(end, 1)[0]
        labels = set(re.findall(r'^(L_[0-9A-F]+):', body, re.M))
        missing = set(re.findall(r'goto (L_[0-9A-F]+);', body)) - labels
        traps = ''.join(f'{label}:throw std::runtime_error("unselected edge {label}");\n' for label in sorted(missing))
        functions.append(f'void {name}(Cpu&c,std::uint32_t entry,std::uint32_t depth){{{body}\nreturn;\n{traps}}}\n')
    return ''.join(functions)


@pytest.fixture(scope='module')
def viewer_unit():
    generated = private_path('generated/retail-2f0a3fe2-text-ascii', 'AT1_WIDE_GENERATED', 'AT1_GENERATED')
    if generated is None or not (generated / 'unit_0075.cpp').is_file():
        pytest.skip('private viewer AOT unavailable')
    unit = (generated / 'unit_0075.cpp').read_text()
    assert hashlib.sha256(unit.encode()).hexdigest() == '864668269284fe1ff103b2bfacbf6dcb7b8511442f4fd1400062add87e5547a6'
    return unit


@pytest.mark.parametrize('name,spans,table,expected', CASES, ids=[case[0] for case in CASES])
def test_viewer(name, spans, table, expected, viewer_unit, tmp_path):
    args = []
    if table or name == 'reyvateil_deeper_source':
        elf = private_path('retail-files/SLPS_256.04', 'AT1_ELF')
        if elf is None or not elf.is_file():
            pytest.skip('private retail ELF unavailable')
        data = elf.read_bytes()
        assert hashlib.sha256(data).hexdigest() == '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
        if table:
            address, size = table
            arg = tmp_path / 'table'
            offset = address - 0xff000
            arg.write_bytes(data[offset:offset + size])
            args.append(arg)
    compiler = os.environ.get('CXX') or shutil.which('c++')
    if not compiler:
        pytest.skip('C++20 compiler unavailable')
    (tmp_path / 'viewer_handlers.inc').write_text(handlers(viewer_unit, spans))
    binary = tmp_path / 'viewer'
    subprocess.run([*shlex.split(compiler), '-std=c++20', '-O1', '-fsanitize=address,undefined',
                    '-fno-sanitize-recover=all', '-no-pie', '-I', tmp_path, '-I', TESTS.parent / 'upstream/runtime/runtime/include',
                    TESTS / (name + '.cpp'), '-o', binary], check=True, timeout=90)
    env = os.environ | {'ASAN_OPTIONS': os.environ.get('ASAN_OPTIONS', '') + ':detect_leaks=0'}
    result = subprocess.run([binary, *args], env=env, check=True, capture_output=True, text=True, timeout=30)
    assert expected in result.stdout
