"""Exercise the retail battle initiative clock and UI lane against its AOT."""

import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess

import pytest

from test_native_battle_targets import ELF, GEN, ROOT, RUNTIME, extract, profiles
import instrument_battle_initiative as initiative


def test_retail_battle_initiative(tmp_path):
    if not GEN or not ELF or not GEN.is_dir() or not ELF.is_file():
        pytest.skip('installed retail ELF and generated AOT required')
    files = {name: (GEN / name).read_bytes() for name in initiative.SPANS}
    initiative.verify(files, profiles.validate_elf(ELF.read_bytes(), profiles.load_profile()))
    original = files['unit_0039.cpp'].decode()
    replacement = initiative.instrument(original, 'unit_0039.cpp')
    original = original.replace('unit_0034(c, 19u, depth + 1u)', 'battle_update(c)')
    replacement = replacement.replace('unit_0034(c, 19u, depth + 1u)', 'battle_update(c)')
    span = ((0x1e69ec, 0x1e7ddc),)
    declarations = []
    for pc in (0x1e69ec, 0x1e6b34, 0x1e6cd8, 0x1e6f20, 0x1e7050, 0x1e70f4, 0x1e720c,
               0x1e74e0, 0x1e74f8, 0x1e7588, 0x1e7590, 0x1e7598, 0x1e7710, 0x1e7934,
               0x1e799c, 0x1e7a0c, 0x1e7b18, 0x1e7b58, 0x1e7b98, 0x1e7bf4, 0x1e7c4c,
               0x1e7c6c, 0x1e7d68, 0x1e7da4):
        entry = re.search(rf'^    case (\d+u): goto L_{pc:08X};', original, re.M)[1]
        declarations.append(f'constexpr unsigned entry_{pc:x} = {entry};\n')
    (tmp_path / 'sources.hpp').write_text(
        ''.join(declarations)
        + extract('0021', files['unit_0021.cpp'].decode(), ((0x1848cc, 0x18496c),))
        + extract('0034', files['unit_0034.cpp'].decode(), ((0x1d354c, 0x1d35dc), (0x1d3710, 0x1d3778),
                                                         (0x1d385c, 0x1d38b0)))
        + extract('0035', files['unit_0035.cpp'].decode(), ((0x1d73e4, 0x1d759c),))
        + extract('0044', files['unit_0044.cpp'].decode(), ((0x213560, 0x213570),))
        + extract('00B4', files['unit_00B4.cpp'].decode(), ((0x3d0538, 0x3d0588),))
        + extract('00B5', files['unit_00B5.cpp'].decode(), ((0x3d5f00, 0x3d5f58),))
        + 'namespace retail {\n' + extract('0039', original, span) + '}\n'
        + 'namespace native {\n' + extract('0039', replacement, span) + '}\n'
    )
    binary = tmp_path / 'battle-initiative'
    cmd = shlex.split(os.environ.get('CXX') or shutil.which('clang++') or 'clang++')
    cmd += ['-std=c++20', '-O1', '-Wno-attributes', '-I'+str(ROOT/'native'), '-I'+str(RUNTIME/'include'),
            '-I'+str(tmp_path), str(Path(__file__).with_name('native_battle_initiative_cpu.cpp')), '-o', str(binary)]
    for args in (cmd, [str(binary), str(ELF)]):
        run = subprocess.run(args, text=True, capture_output=True, timeout=120)
        assert run.returncode == 0, run.stdout + run.stderr
