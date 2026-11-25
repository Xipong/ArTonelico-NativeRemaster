"""Headless replay of captured HUD endpoints with live retail descriptor bytes.

The retained trace/state/AOT are private inputs, never committed or modified.
Caller frames are built from the pinned generated prologues, not a live stack.
"""
from __future__ import annotations

import hashlib
import json
import os
from pathlib import Path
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
        uv = [u | v << 16 for u, v in (vertex['uv'] for vertex in d['vertices'])]
        rows.append(kind+' '+' '.join(f'{n:x}' for n in (descriptor, sprite, route, *xyz, *uv)))

    def card(id_, base, digits, has_mp=False):
        for i in range(5):
            item(id_+i, 'R', base, route=i)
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


def selected_frame_producer(predecessor):
    files = {n: (predecessor/n).read_bytes() for n in wide.COMPOSITION_UNITS}
    transformed, _ = wide.composition_transform(files, True)
    unit7 = (predecessor/'unit_0007.cpp').read_bytes()
    assert hashlib.sha256(unit7).hexdigest() == '18d9161be631d24d2bd5c30e5f4937ea8fecb7ace482be49b85b33bfdc1b1ce6'
    u5, u6, u7, u8 = (transformed['unit_0005.cpp'].decode(), transformed['unit_0006.cpp'].decode(),
                       unit7.decode(), transformed['unit_0008.cpp'].decode())

    def part(text, start, end):
        return text[text.index(start):text.index(end, text.index(start)+len(start))]

    def block(text, start, end):
        return part(text, f'L_{start}:\n', f'L_{end}:\n')

    frame = part(u7, 'L_0011FDD0:\n', '    set32(c.r[6], ld32((c.r[5].w[0])));')
    tail_call = '[[clang::musttail]] return unit_0008(c, 71u, depth);'
    assert frame.count(tail_call) == 1
    frame = frame.replace(tail_call, 'goto L_00120CEC;')
    # Trap the unsupported non-stretch branch. After the five stretched draws,
    # skip the four unaffected corners at this bounded consumer's boundary.
    frame += '    __builtin_trap();\n' + block(u8,'00120CEC','00120E4C')
    frame += '    goto L_00120EF4;\n' + block(u8,'00120EF4','00120F24')
    pieces = (
        ('init_frame', block(u7,'0011FBF0','0011FC64')),
        ('draw_stretch_leaf', block(u5,'00114CCC','00114F44')),
        ('draw_stretch', block(u5,'001158F0','00115948')),
        ('draw_frame', frame),
        ('battle_charge_list', block(u6,'00119060','00119088')),
        ('original_list_loop', block(u5,'001163B0','00116420')),
        ('battle_frame', block(u5,'00116D20','00116DEC')+block(u5,'00117154','0011715C')+
         '    c.pc = 0x11715c; return;\n'),
    )
    out = '#include "at1_widescreen.hpp"\n#include "ps2/generated.hpp"\nusing namespace ps2;\n'
    out += ''.join(f'void unit_000{i}(Cpu&,unsigned,unsigned);\n' for i in (1,3,4,5,7))
    out += 'void record_charge_row(Cpu &);\n'
    out = '#include "at1_battle_numbers_source.hpp"\n' + out
    out += ''.join(f'void {name}(Cpu &c, unsigned depth) {{\n{body}}}\n' for name, body in pieces)
    # Exercise the same entry as the production native-list transform. The
    # original 1163B0 loop still passes each descriptor and its shared origin.
    out = out.replace('L_001163E4:\n', 'L_001163E4:\n    at1_battle_numbers_source::draw_list(c);\n', 1)
    out += '''
void unit_0005(Cpu &c,unsigned entry,unsigned depth) {
    switch(entry) {
    case 39: draw_stretch_leaf(c,depth); return;
    case 88: draw_stretch(c,depth); return;
    case 136: original_list_loop(c,depth); return;
    case 148: record_charge_row(c); c.pc=c.r[31].w[0]; return;
    }
    __builtin_trap();
}
void unit_0007(Cpu &c,unsigned entry,unsigned depth) {
    switch(entry) {
    case 185: init_frame(c,depth); return;
    case 188: draw_frame(c,depth); return;
    }
    __builtin_trap();
}
'''
    return out


@pytest.fixture(scope='module')
def retail_battle_producer(tmp_path_factory):
    keys = ('AT1_ELF', 'AT1_WIDE_GENERATED')
    if not all(k in os.environ for k in keys):
        pytest.skip('set '+', '.join(keys)+' to the private retail inputs')
    elf, predecessor = (Path(os.environ[k]) for k in keys)
    wide.elf_binding(elf)
    obj = tmp_path_factory.mktemp('battle-hud-headless')
    (obj/'battle-frame.cpp').write_text(selected_frame_producer(predecessor))
    binary = obj/'battle-hud-headless'
    subprocess.run([*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-mavx2',
                    '-O1', '-g', '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
                    '-I'+str(ROOT/'upstream/runtime/runtime/include'),
                    ROOT/'tests/battle_hud_widescreen.cpp', obj/'battle-frame.cpp',
                    ROOT/'upstream/runtime/runtime/src/at1_widescreen.cpp', '-o', binary], check=True, timeout=120)
    return binary, elf


def test_retail_battle_charge_source(retail_battle_producer):
    subprocess.run(retail_battle_producer, check=True, timeout=20)


def test_retail_battle_hud_headless(retail_battle_producer, tmp_path):
    keys = ('AT1_BATTLE_TRACE', 'AT1_BATTLE_STATE')
    if not all(k in os.environ for k in keys):
        pytest.skip('set '+', '.join(keys)+' to the private retail inputs')
    trace, archive = (Path(os.environ[k]) for k in keys)
    binary, elf = retail_battle_producer
    obj = tmp_path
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
    subprocess.run([binary, elf, obj/'battle-lists.bin', obj/'battle-rows.txt'], check=True, timeout=20)
    assert (ROOT/'native/at1_battle_hud.hpp').read_bytes() == (
        ROOT/'upstream/runtime/runtime/include/at1_battle_hud.hpp').read_bytes()
