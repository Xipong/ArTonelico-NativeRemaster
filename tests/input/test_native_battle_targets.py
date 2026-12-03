"""Compare the composed target plan to the installed retail AOT on the CPU."""

import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys

import pytest
from retail_test_inputs import private_path

ROOT = Path(__file__).resolve().parents[2]
RUNTIME = ROOT / 'upstream/runtime/runtime'
GEN = private_path('generated/retail-2f0a3fe2-text-ascii', 'AT1_WIDE_GENERATED', 'AT1_GENERATED')
ELF = private_path('retail-files/SLPS_256.04', 'AT1_ELF')
sys.path.insert(0, str(ROOT / 'tools'))
import instrument_battle_targets as targets
import resource_profile as profiles


def extract(unit, source, ranges):
    bodies = ''.join(targets.block(source, lo, hi) for lo, hi in ranges)
    labels = set(re.findall(r'^(L_[0-9A-F]{8}):', bodies, re.M))
    cases = ''.join(line + '\n' for line in source.splitlines()
                    if (m := re.match(r'^    case \d+u: goto (L_[0-9A-F]{8});', line))
                    and m[1] in labels)
    table = source[source.index(f'const std::uint16_t entries_{unit}'):
                   source.index(f'void unit_{unit}(')]
    return (table + f'void unit_{unit}(Cpu &c, unsigned entry, unsigned depth) {{\n'
            + ('dispatch_entry:\n' if 'goto dispatch_entry;' in bodies else '')
            + '    switch(entry){\n' + cases + '    default: bad_entry(c,0); return;\n    }\n'
            + bodies + '\n}\n')


def test_retail_battle_target_plan(tmp_path):
    if not GEN or not ELF or not GEN.is_dir() or not ELF.is_file():
        pytest.skip('installed retail ELF and generated AOT required')
    names = set(targets.SPANS) | {'unit_0035.cpp', 'unit_00B4.cpp', 'unit_00B5.cpp'}
    files = {name: (GEN / name).read_bytes() for name in names}
    targets.verify(files, profiles.validate_elf(ELF.read_bytes(), profiles.load_profile()))
    original = files['unit_0038.cpp'].decode()
    replacement = targets.instrument(original, 'unit_0038.cpp')
    ranges = ((0x1e1a54, 0x1e2228), (0x1e2448, 0x1e2988))
    src = tmp_path / 'sources.hpp'
    src.write_text(
        extract('0034', files['unit_0034.cpp'].decode(), ((0x1d2800, 0x1d2834),
                (0x1d3710, 0x1d3778), (0x1d385c, 0x1d38b0), (0x1d3968, 0x1d3ad4)))
        + extract('0035', files['unit_0035.cpp'].decode(), ((0x1d632c, 0x1d6628),))
        + extract('00B4', files['unit_00B4.cpp'].decode(), ((0x3d0538, 0x3d0588),))
        + extract('00B5', files['unit_00B5.cpp'].decode(), ((0x3d5f00, 0x3d5f58),))
        + 'namespace retail {\n' + extract('0038', original, ranges) + '}\n'
        + 'namespace native {\n' + extract('0038', replacement, ranges) + '}\n'
    )
    binary = tmp_path / 'battle-targets'
    cmd = shlex.split(os.environ.get('CXX') or shutil.which('clang++') or 'clang++')
    cmd += ['-std=c++20', '-O1', '-Wno-attributes', '-I'+str(ROOT/'native'), '-I'+str(RUNTIME/'include'),
            '-I'+str(tmp_path), str(Path(__file__).with_name('native_battle_targets_cpu.cpp')), '-o', str(binary)]
    for args in (cmd, [str(binary), str(ELF)]):
        run = subprocess.run(args, text=True, capture_output=True, timeout=120)
        assert run.returncode == 0, run.stdout + run.stderr
