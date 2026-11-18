"""Headless replay of captured HUD endpoints with live retail descriptor bytes.

The retained trace/state/AOT are private inputs, never committed or modified.
Caller frames are built from the pinned generated prologues, not a live stack.
"""
from __future__ import annotations

import json
import os
from pathlib import Path
import re
import shlex
import struct
import subprocess
import sys
import zipfile

import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import instrument_widescreen_units as wide  # noqa: E402
from native_state_layout import read_layout  # noqa: E402


def captured_rows(path, elf):
    raw = [json.loads(line[len('[gs-raw] '):]) for line in path.read_text().splitlines()
           if line.startswith('[gs-raw] ')]
    assert len(raw) == 635 and [d['primitive'] for d in raw] == list(range(635))
    assert {d['render_frame'] for d in raw} == {27998}
    hud = raw[531:611]
    assert {d['tex0'] for d in hud} == {raw[530]['tex0']}
    assert {len(d['vertices']) for d in hud} == {2}
    rows = []

    def item(id_, kind, descriptor, sprite=0, route=0):
        d = raw[id_]
        assert id_ == 531 + len(rows)
        if kind == 'B':
            assert d['attr'] == 70
        else:
            assert d['attr'] == 342
        if kind == 'S':
            _, u, v = struct.unpack_from('<3h', elf, sprite - 0xff000)
            assert d['vertices'][0]['uv'] == [u*16+8, v*16+8]
        xyz = [x | y << 16 | z << 32 for x, y, z in (v['xyz'] for v in d['vertices'])]
        rows.append(kind+' '+' '.join(f'{n:x}' for n in (descriptor, sprite, route, *xyz)))

    def card(id_, base, digits, has_mp=False):
        for i, route in enumerate((0, 1, 1, 2, 2)):
            item(id_+i, 'T', base, route=route)
        for i, (corner, ra) in enumerate(zip((0, 2, 6, 8), (0x120e94, 0x120eb4, 0x120ed4, 0x120ef4))):
            item(id_+5+i, 'C', base, 0x49d7c8+20*corner, ra)
        u, v = (n//16 for n in raw[id_+9]['vertices'][0]['uv'])
        names = [0x49d970+i*20 for i in range(8)]
        name = next(a for a in names if struct.unpack_from('<hh', elf, a+2-0xff000)==(u,v))
        item(id_+9, 'S', base+48, name)

        def line(at, row, label, number_count, bars):
            item(at, 'S', base+48*row, label)
            at += 1
            for i in range(number_count):
                item(at+i, 'N', base+48*(row+1))
            at += number_count
            item(at, 'S', base+48*(row+2), 0x49db28)
            at += 1
            for i in range(number_count):
                item(at+i, 'N', base+48*(row+3))
            at += number_count
            item(at, 'S', base+48*(row+4), 0x49d87c)
            for i in range(bars):
                item(at+1+i, 'B', base+48*(row+5), route=0x1246d8 if i<2 else 0x12487c)
        line(id_+10, 2, 0x49da10, digits, 2)
        if has_mp:
            line(id_+23, 8, 0x49da24, digits, 4)

    card(531, 0x4a2d78, 3)
    card(552, 0x4a2d78, 3)
    card(573, 0x4a2f28, 4, True)
    assert len(rows) == 80
    return '\n'.join(rows)+'\n'


def selected_stores(predecessor):
    files = {n: (predecessor/n).read_bytes() for n in wide.COMPOSITION_UNITS}
    transformed, _ = wide.composition_transform(files, True)
    unit = transformed['unit_0008.cpp'].decode()
    regions = ('00120570', '001209B8', '00120C80')
    out = '#include "at1_widescreen.hpp"\n#include "ps2/generated.hpp"\nusing namespace ps2;\n'
    out += 'void tile_stores(Cpu &c, unsigned route) { switch(route) {\n'
    for i, label in enumerate(regions):
        body = unit.split(f'\nL_{label}:\n', 1)[1].split('\nL_', 1)[0]
        # Execute exact production statements, including the terminating
        # branch's delay-slot store; omit branch/register machinery only.
        stores = re.findall(r'st64\([^;]+\.party_panel_xyz\([^;]+;', body)
        assert len(stores) == 2
        out += f'case {i}:\n' + '\n'.join(stores) + '\nreturn;\n'
    return out + '} __builtin_trap(); }\n'


def test_retail_battle_hud_headless():
    keys = ('AT1_ELF', 'AT1_WIDE_GENERATED', 'AT1_BATTLE_TRACE', 'AT1_BATTLE_STATE')
    if not all(k in os.environ for k in keys):
        pytest.skip('set '+', '.join(keys)+' to the private retail inputs')
    elf, predecessor, trace, archive = (Path(os.environ[k]) for k in keys)
    wide.elf_binding(elf)
    obj = Path(os.environ['AGENT_OBJ_DIR'])
    with zipfile.ZipFile(archive) as z:
        matches = [n for n in z.namelist() if n.endswith('f028000/report.state')]
        assert len(matches) == 1
        with z.open(matches[0]) as f:
            layout = read_layout(f)
            assert layout.frame == 28000
            f.seek(layout.ram_offset + 0x4a2d78)
            state = f.read(0x4a31f8 - 0x4a2d78)
    assert len(state) == 0x4a31f8 - 0x4a2d78
    assert struct.unpack_from('<I', state, 0)[0] == 0x49d7c8
    assert struct.unpack_from('<I', state, 0x4a30d8 - 0x4a2d78 + 20)[0] != 0x270f
    (obj/'battle-lists.bin').write_bytes(state)
    (obj/'battle-rows.txt').write_text(captured_rows(trace, elf.read_bytes()))
    (obj/'battle-tiles.cpp').write_text(selected_stores(predecessor))
    binary = obj/'battle-hud-headless'
    subprocess.run([*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-mavx2',
                    '-O1', '-g', '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
                    '-I'+str(ROOT/'upstream/runtime/runtime/include'),
                    ROOT/'tests/battle_hud_widescreen.cpp', obj/'battle-tiles.cpp',
                    ROOT/'upstream/runtime/runtime/src/at1_widescreen.cpp', '-o', binary], check=True, timeout=120)
    subprocess.run([binary, elf, obj/'battle-lists.bin', obj/'battle-rows.txt'], check=True, timeout=20)
    assert (ROOT/'native/at1_battle_hud.hpp').read_bytes() == (
        ROOT/'upstream/runtime/runtime/include/at1_battle_hud.hpp').read_bytes()
