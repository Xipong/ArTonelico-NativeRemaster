"""Execute the action, delayed effects, reinforcement roster and turn settlement."""
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys

from input.test_native_battle_targets import extract

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/'tools'))
import instrument_battle_effect_identity as identity
from game_source_bindings import ElfImage

# Rendering and unrelated setup services are outside this replay. All roster
# selection, removal, compaction, insertion and dispatch code runs from AOT.
SPANS = {
    '0034': ((0x1d2c30, 0x1d32a8), (0x1d35dc, 0x1d368c),
             (0x1d3710, 0x1d3778), (0x1d385c, 0x1d3968), (0x1d3c98, 0x1d3de8)),
    '0038': ((0x1e15fc, 0x1e19cc),),
    '0039': ((0x1e6edc, 0x1e6f20), (0x1e7b18, 0x1e7b58)),
    '003D': ((0x1f50d0, 0x1f51c0),),
    '0044': ((0x213c18, 0x213fd8),),
    '0045': ((0x214ab8, 0x214b7c), (0x214d4c, 0x214d8c), (0x214f2c, 0x21523c),
             (0x215c80, 0x216458), (0x216638, 0x216674)),
}


def test_summoning_keeps_action_owner_and_recipient(raw_aot, tmp_path):
    files = {f'unit_{u}.cpp': (raw_aot/f'unit_{u}.cpp').read_bytes() for u in SPANS}
    elf = Path(os.environ['AT1_ELF'])
    identity.verify(files, ElfImage(elf.read_bytes()))
    call = re.compile(r'unit_[\dA-F]{4}\(c, \d+u, depth \+ 1u\)(?=; else \{ c.pc = (0x[\dA-F]+)u)')
    def bind(match):
        pc = int(match[1], 16)
        if any(lo <= pc < hi for spans in SPANS.values() for lo, hi in spans):
            return match[0]
        return f'service(c, {pc:#x})'
    out = ''
    for name in ('retail', 'candidate'):
        out += f'namespace {name} {{\n'
        out += ''.join(f'void unit_{u}(Cpu&, unsigned, unsigned);\n' for u in SPANS)
        out += 'void service(Cpu&, unsigned);\n'
        for u, spans in SPANS.items():
            filename = f'unit_{u}.cpp'
            source = files[filename].decode()
            if name == 'candidate' and filename in identity.SPANS:
                source = identity.instrument(source, filename)
            out += call.sub(bind, extract(u, source, spans))
        out += '''void service(Cpu& c, unsigned pc) {
    if (pc == 0x1f3b84) {
        const unsigned ra = c.r[31].w[0];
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
                    '-I'+str(ROOT/'upstream/runtime/runtime/include'),
                    str(Path(__file__).with_name('battle_reinforcement.cpp')), '-o', str(exe)], check=True)
    subprocess.run([str(exe), str(elf)], check=True)
