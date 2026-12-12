"""Native effect plans compared with the original dispatcher/author calls."""
from hashlib import sha256
import re

from rendering.effects.effect_cpu_fixture import ENGINE, HERE, RUNTIME, author_program, effect_inputs, run_native


def test_plain_and_layered_plans_retail(tmp_path):
    elf, generated = effect_inputs('effect plan comparison requires pinned retail AOT in CI',
                                   'requires private pinned JP ELF and original generated units')
    from rendering.effects.retail_author import UNIT_PINS, authenticate_elf
    authenticate_elf(elf.read_bytes())

    def read(n):
        name = f'unit_{n:04X}.cpp'
        raw = (generated/name).read_bytes()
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
    harness = (HERE / 'retail_effect_author_cpu.cpp').read_text('ascii')
    (tmp_path/'effect_plan_memory.inc').write_text(
        harness[harness.index('namespace ps2 {'):harness.index('\nnamespace gen {')], encoding='ascii')
    binary = author_program(
        'effect_plain_plan_cpu.cpp', includes=(ENGINE / 'include', RUNTIME, tmp_path),
        flags=('-iquote', HERE, '-UNDEBUG', '-ffp-contract=off'),
    ).build(tmp_path / 'effect-plain-plans')
    run_native(binary, elf)
