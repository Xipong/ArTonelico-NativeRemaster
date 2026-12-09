"""Native effect plans compared with the original dispatcher/author calls."""
from hashlib import sha256
import os
from pathlib import Path
import re
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[3]


def test_plain_and_layered_plans_retail(tmp_path):
    elf, generated = os.getenv('AT1_ELF'), os.getenv('AT1_SYSTEM_MENU_GENERATED')
    if not elf or not generated:
        if os.getenv('GITHUB_ACTIONS') or os.getenv('AT1_REQUIRE_AOT'):
            pytest.fail('effect plan comparison requires pinned retail AOT in CI')
        pytest.skip('requires private pinned JP ELF and original generated units')
    sys.path.insert(0, str(ROOT/'tools'))
    from rendering.effects.retail_author import UNIT_PINS, authenticate_elf
    authenticate_elf(Path(elf).read_bytes())

    def read(n):
        name = f'unit_{n:04X}.cpp'
        raw = (Path(generated)/name).read_bytes()
        assert sha256(raw).hexdigest() == UNIT_PINS[name]
        return raw.decode('ascii')

    def body(source, start, end):
        return source[source.index(f'\nL_{start:08X}:\n')+1:source.index(f'\nL_{end:08X}:\n')+1]

    e, f = read(0x1e), read(0x1f)
    blocks = body(f, 0x17e110, 0x17e5f0) + body(f, 0x17f0bc, 0x17f2a4)
    slots = [(int(slot), pc) for slot, pc in re.findall(r'case (\d+)u: goto L_([0-9A-F]+);', f)
             if f'L_{pc}:\n' in blocks]
    entries = f[f.index('const std::uint16_t entries_001F'):f.index('\n};')+4]
    source = entries + '\nvoid unit_001F(Cpu &c,unsigned entry,unsigned depth) {\ndispatch_entry:\nswitch(entry) {\n'
    source += ''.join(f'case {slot}: goto L_{pc};\n' for slot, pc in slots)
    source += 'default: std::abort();\n}\n' + blocks + 'std::abort();\n}\n'
    source += 'void source_layout(Cpu &c,unsigned,unsigned) {\n' + body(e, 0x17995c, 0x1799b0) + '}\n'
    (tmp_path/'effect_plain_plan_retail.inc').write_text(source, encoding='ascii')
    harness = (ROOT/'tests/rendering/effects/retail_effect_author_cpu.cpp').read_text('ascii')
    (tmp_path/'effect_plan_memory.inc').write_text(
        harness[harness.index('namespace ps2 {'):harness.index('\nnamespace gen {')], encoding='ascii')
    binary = tmp_path/'effect-plain-plans'
    subprocess.run([
        os.getenv('AT1_EFFECT_TRACE_CXX', os.getenv('CXX', 'clang++')), '-std=c++20', '-iquote', ROOT / 'tests/rendering/effects', '-O1', '-UNDEBUG',
        '-ffp-contract=off', '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
        '-I', ROOT/'upstream/runtime/engine/include', '-I', ROOT/'upstream/runtime/runtime/include',
        '-I', tmp_path, ROOT/'tests/rendering/effects/effect_plain_plan_cpu.cpp', '-o', binary,
    ], check=True, timeout=90)
    subprocess.run([binary, elf], check=True, timeout=30)
