import os
from pathlib import Path
import re
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[2]


def test_native_field_interaction_actual_aot(tmp_path):
    aot = os.environ.get('AT1_GENERATED')
    elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
    if not aot or not elf.is_file():
        pytest.skip('original AT1_GENERATED and AT1_ELF required')
    sys.path.insert(0, str(ROOT / 'tools'))
    from game_source_bindings import ElfImage
    import instrument_scene_units as hooks

    spans = (
        ('unit_0026.cpp', 0x19a100, 0x19a10c),
        ('unit_0027.cpp', 0x19c714, 0x19c740),
        ('unit_002B.cpp', 0x1af0a8, 0x1af104),
        ('unit_002C.cpp', 0x1b23a8, 0x1b23e4),
        ('unit_002C.cpp', 0x1b2df8, 0x1b2e38),
        ('unit_002D.cpp', 0x1b4ffc, 0x1b5034),
        ('unit_0031.cpp', 0x1c50c4, 0x1c50e4),
        ('unit_0031.cpp', 0x1c7934, 0x1c7c48),
        ('unit_0031.cpp', 0x1c7d64, 0x1c7fd0),
        ('unit_00B2.cpp', 0x3cabc8, 0x3caf60),
        ('unit_00B2.cpp', 0x3cb090, 0x3cb0a8),
        ('unit_00B3.cpp', 0x3cd168, 0x3cd330),
    )
    owners = {name for name, *_ in spans} | {name for name, *_ in hooks.FIELD_INTERACTION_SPANS}
    files = {name: (Path(aot) / name).read_bytes() for name in owners}
    hooks.validate_field_interaction(files, ElfImage(elf.read_bytes()))

    body = '\n'.join(hooks.block(files[name].decode(), lo, hi) for name, lo, hi in spans)
    body = re.sub(
        r'if \(depth < kMaxDepth\) unit_\w+\(c, \d+u, depth \+ 1u\); else \{ c.pc = (0x[0-9A-F]+u); return; \}',
        r'c.pc = \1; run(c);', body)
    body = body.replace('[[clang::musttail]] return unit_00B2(c, 272u, depth);',
                        'c.pc = 0x3cabc8; return run(c);')
    body = body.replace('[[clang::musttail]] return unit_00B3(c, 141u, depth);',
                        'c.pc = 0x3cd168; return run(c);')
    entries = [lo for _, lo, _ in spans] + [0x1c7e88, 0x1c7fb0, 0x3caf48]
    dispatch = ''.join(f'case {pc:#x}: goto L_{pc:08X};\n' for pc in entries)
    output = 'namespace oracle { using namespace ps2; void run(Cpu &c) { switch(c.pc) {\n'
    output += dispatch + ('default: throw std::runtime_error("unexpected interaction source call at decimal PC "'
                          ' + std::to_string(c.pc));\n}\n')
    output += body + '}\n}\n'
    staged = hooks.instrument_field_interaction(files['unit_0031.cpp'].decode())
    output += ('namespace installed { using namespace ps2; void run(Cpu &c) {\n'
               + hooks.block(staged, 0x1c7934, 0x1c7c48) + '}\n}\n')

    # Keep the real caller's trigger priority and post-selection action. The
    # outer field update continues from either of these code boundaries.
    gate = hooks.block(files['unit_0030.cpp'].decode(), 0x1c1138, 0x1c11ac)
    gate = re.sub(
        r'if \(depth < kMaxDepth\) unit_\w+\(c, \d+u, depth \+ 1u\); else \{ c.pc = (0x[0-9A-F]+u); return; \}',
        r'call(\1);', gate)
    for flavor in ('original', 'native'):
        selected = 'installed::run(c)' if flavor == 'native' else 'oracle::run(c)'
        output += f'namespace {flavor}_entry {{ using namespace ps2; void run(Cpu &c) {{\n'
        output += 'auto call = [&](unsigned target) { c.pc = target;\n'
        output += f'if (target == 0x1c7934) {{ {selected}; return; }}\n'
        output += ('if (target == 0x108588) { ++fixture::accepted_actions; c.pc=c.r[31].w[0]; return; }\n'
                   'oracle::run(c); };\n' + gate +
                   'L_001C11AC: c.pc=0x1c11ac; return;\nL_001C16BC: c.pc=0x1c16bc; return;\n}\n}\n')
    (tmp_path / 'field_interaction_aot.inc').write_text(output)

    binary = tmp_path / 'interaction'
    commands = [
        os.environ.get('CXX', 'clang++'), '-std=c++20', '-O2', '-g', '-Wall', '-Wextra', '-Werror',
        '-Wno-unused-label', '-ffp-contract=off', '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
        '-I' + str(tmp_path), '-I' + str(ROOT / 'native'),
        '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
        '-I' + str(ROOT / 'upstream/runtime/engine/include'),
        str(ROOT / 'tests/input/native_field_interaction_cpu.cpp'), '-o', str(binary),
    ]
    build = subprocess.run(commands, capture_output=True, text=True, timeout=90)
    assert build.returncode == 0, build.stdout + build.stderr
    result = subprocess.run([str(binary), str(elf)], capture_output=True, text=True, timeout=120)
    assert result.returncode == 0, result.stdout + result.stderr
    assert 'field interaction PASS' in result.stdout
