"""Execute the action, delayed effects, reinforcement roster and turn settlement."""
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
import struct

import pytest

from input.test_native_battle_targets import extract

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/'tools'))
from native_compilation_fixture import compilation
from game_source_bindings import ElfImage
import program_image
from artonelico_resources import parse_evd

# Rendering and unrelated setup services are outside this replay. All roster
# selection, removal, compaction, insertion and dispatch code runs from AOT.
SPANS = {
    '0034': ((0x1d2c30, 0x1d32a8), (0x1d35dc, 0x1d3710),
             (0x1d3710, 0x1d3778), (0x1d385c, 0x1d3968), (0x1d3c98, 0x1d3de8)),
    '0038': ((0x1e15fc, 0x1e19cc),),
    '0039': ((0x1e6edc, 0x1e6f20), (0x1e7b18, 0x1e7b58)),
    '003C': ((0x1f2cf8, 0x1f2dc8), (0x1f2fc0, 0x1f39b4)),
    '003D': ((0x1f50d0, 0x1f51c0),),
    '00B4': ((0x3d0538, 0x3d0588),),
    '00B5': ((0x3d5f00, 0x3d5f58),),
    '0044': ((0x213c18, 0x213fd8),),
    '0045': ((0x2148a4, 0x21491c), (0x214984, 0x2149c8), (0x214ed4, 0x214f2c), (0x214ab8, 0x214b7c), (0x214d4c, 0x214d8c), (0x214f2c, 0x21523c),
             (0x215c80, 0x216458), (0x216638, 0x216674)),
}


def test_summoning_keeps_action_owner_and_recipient(raw_aot, tmp_path):
    elf = Path(os.environ['AT1_ELF'])
    product = compilation('resource', raw=raw_aot, elf=elf)
    call = re.compile(r'unit_[\dA-F]{4}\(c, \d+u, depth \+ 1u\)(?=; else \{ c.pc = (0x[\dA-F]+)u)')
    def bind(match):
        pc = int(match[1], 16)
        if any(lo <= pc < hi for spans in SPANS.values() for lo, hi in spans):
            return match[0]
        return f'service(c, {pc:#x})'
    out = '#include "at1_battle_admission_source.hpp"\n'
    for name in ('retail', 'candidate'):
        out += f'namespace {name} {{\n'
        out += ''.join(f'void unit_{u}(Cpu&, unsigned, unsigned);\n' for u in SPANS)
        out += 'void service(Cpu&, unsigned);\n'
        for u, spans in SPANS.items():
            filename = f'unit_{u}.cpp'
            # Keep the independent roster/timeline callees from the retail
            # replay; the four action/effect owners use admitted native code.
            files = product.files if name == 'candidate' and u in ('0034', '0038', '0044', '0045') else product.original
            source = files[filename].decode()
            out += call.sub(bind, extract(u, source, spans))
        out += '''void service(Cpu& c, unsigned pc) {
    if (pc == 0x1f3b84) {
        const unsigned ra = c.r[31].w[0];
        unsigned source = actor(2);
        unsigned species = ld32(source+40);
        unsigned bank = ld16(0x6f2620+64*species+42);
        unsigned ability = 0x6f8fc8+180*bank+20*(species==120 ? 7 : 1);
        unsigned skill = ld16(ability);
        check(skill==(species==120 ? 152u : 243u), "authored skill");
        unsigned descriptor = battle+0x1b3b00;
        st16(descriptor, ld16(0x6e64a0+24*skill+16));
        check(ld16(descriptor)==50 && ld32(ability+4)==ld32(ability+8), "authored summon parameters");
        st32(descriptor+4,ld32(ability+4));
        set32(c.r[4],descriptor+16); set32(c.r[5],source); set32(c.r[6],source); set32(c.r[7],descriptor);
        unit_003C(c, entries_003C[0x2fc0/4], 0);
        check(c.pc==ra,"authored summon planner return");
        unsigned lane=battle+0xcd920+2768*boss_id;
        if (ld32(lane+160)) {
            check(ld8(lane+10)==41 && ld32(lane)==ld32(ability+4),"planner commits to caster");
            st8(lane+16+10,18); // second test command writes the next effect to the same recipient
            st32(lane+160,2);
        }
        set32(c.r[4], battle + 0xcd920);
        unit_0044(c, entries_0044[0x3c18 / 4], 0);
        check(c.pc == ra, "effect scheduler return");
    } else service_outside_replay(c, pc);
}
}\n'''
    (tmp_path/'reinforcement.inc').write_text(out)
    exe = tmp_path/'reinforcement'
    subprocess.run([*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1', '-mavx2',
                    '-Wno-attributes', '-I'+str(ROOT/'native'), '-I'+str(tmp_path),
                    '-I'+str(ROOT/'upstream/runtime/runtime/include'), '-I'+str(ROOT/'upstream/runtime/core/runtime/include'),
                    str(Path(__file__).with_name('battle_reinforcement.cpp')), '-o', str(exe)], check=True)
    subprocess.run([str(exe), str(elf)], check=True)


@pytest.mark.parametrize('event_id', [404, 405])
def test_elma_retail_formation(event_id):
    installed = os.environ.get('AT1_INSTALLED_GAME_DATA') or os.environ.get('AT1_INSTALLED_TEST_DATA')
    if not installed:
        pytest.skip('installed JP event catalog required')
    root = Path(installed)
    image = ElfImage(program_image.read_directory(root))
    event = parse_evd((root / f'assets/rpk/Event/{event_id}.evd').read_bytes())
    fights = []
    for commands in event.command_blocks:
        cursor = 0
        roster = []
        while cursor < len(commands):
            opcode = struct.unpack_from('<I', commands, cursor)[0] - 0x7ffff000
            if opcode == 0x104:
                roster = []
            elif opcode == 0x10b:
                roster.append(struct.unpack_from('<II', commands, cursor+4))
            elif opcode == 0x1a3:
                fights.append(roster.copy())
            cursor += 4 * max(1, image.u32(0x73abb0+4*opcode))
    assert fights == [[(0,103), (1,103), (2,112), (3,103)]] * 2
