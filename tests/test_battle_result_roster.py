"""Execute both retail result passes and apply their XP rows to party state."""
import os
from pathlib import Path
import shlex
import struct
import subprocess
import sys

import pytest

from input.test_native_battle_targets import extract

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
from artonelico_resources import parse_evd
from game_source_bindings import ElfImage
import program_image
from native_compilation_fixture import compilation


SILVER_HORN = [0, 3, 7, 5]


def test_silver_horn_stages_the_scripted_party():
    # The save formation may vary, but the scene explicitly stages these
    # four party actors before its fight. Read them from the retail program.
    installed = os.environ.get('AT1_INSTALLED_GAME_DATA') or os.environ.get('AT1_INSTALLED_TEST_DATA')
    if not installed:
        pytest.skip('set AT1_INSTALLED_GAME_DATA to exercise the Silver Horn script')
    event = parse_evd((Path(installed) / 'assets/rpk/Event/557.evd').read_bytes())
    image = ElfImage(program_image.read_directory(Path(installed)))
    program = [value[0] for value in struct.iter_unpack('<I', event.command_blocks[0])]
    actors = []
    cursor = 0
    while cursor < len(program):
        opcode = program[cursor] - 0x7ffff000
        if opcode == 0x3f:
            break
        if opcode == 0x10a:
            slot, actor = program[cursor+1:cursor+3]
            assert slot == len(actors)
            actors.append(actor)
        cursor += image.u32(0x73abb0 + 4*opcode)
    assert actors == SILVER_HORN


def test_scripted_stand_ins_receive_one_reward(raw_aot, tmp_path):
    product = compilation('resource', raw=raw_aot)
    original = product.original['unit_0038.cpp'].decode()
    patched = product.files['unit_0038.cpp'].decode()
    ranges = {
        '0021': ((0x184a3c, 0x184a64), (0x185844, 0x1858ac),
                 (0x186cd8, 0x186d74), (0x186dbc, 0x186e24)),
        '0034': ((0x1d2718, 0x1d274c),),
        '0035': ((0x1d632c, 0x1d6628),),
        '0082': ((0x308240, 0x3082b8), (0x3090c4, 0x3090ec)),
    }
    code = '#include "at1_campaign_source.hpp"\n' + ''.join(extract(unit, (raw_aot / f'unit_{unit}.cpp').read_text(), spans)
                   for unit, spans in ranges.items())
    for name, source in (('retail', original), ('candidate', patched)):
        # Stop at the level-up service after all per-actor XP writes.
        code += f'namespace {name} {{\n'
        code += extract('0038', source, ((0x1e39d4, 0x1e3cbc), (0x1e3cd8, 0x1e3d38))).replace(
            'unit_0082(c, 197u, depth + 1u)', 'end_xp_commit(c)')
        code += '}\n'
    code += 'const std::vector<unsigned> silver_horn{' + ', '.join(map(str, SILVER_HORN)) + '};\n'
    (tmp_path / 'battle_results.inc').write_text(code)
    exe = tmp_path / 'results'
    subprocess.run([*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-mavx2',
                    '-O1', '-Wno-attributes', '-I'+str(ROOT/'upstream/runtime/runtime/include'), '-I'+str(ROOT/'upstream/runtime/core/runtime/include'),
                    '-I'+str(tmp_path), '-I'+str(ROOT/'native'), str(Path(__file__).with_name('battle_result_roster.cpp')),
                    '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
