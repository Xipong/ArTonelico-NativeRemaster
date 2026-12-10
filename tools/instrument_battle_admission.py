"""Bind battle turn admission and the Reyvateil interrupt to their native owner."""

import instrument_battle_initiative as initiative
from instrument_battle_initiative import replace_body
from aot_stage import source_block as block, replace_once

OWNER = 'ps2::at1_battle_initiative::'
SOURCE = '#include "at1_battle_admission_source.hpp"\n'

# This final pass must leave no reads from the retired admission field.
UNITS = {
    'unit_0024.cpp': ((0x190560, 0x190598), (0x190c30, 0x190c70)),
    'unit_0033.cpp': ((0x1ce254, 0x1ce27c), (0x1cf678, 0x1cf6d0), (0x1cf8b4, 0x1cf918)),
    'unit_0034.cpp': ((0x1d2fac, 0x1d3000), (0x1d354c, 0x1d35dc)),
    'unit_0035.cpp': ((0x1d537c, 0x1d53cc),),
    'unit_0037.cpp': ((0x1dfb14, 0x1dfb44),),
    'unit_0038.cpp': ((0x1e10a8, 0x1e10e8), (0x1e1130, 0x1e1180)),
    'unit_0039.cpp': ((0x1e69ec, 0x1e7ddc),),
    'unit_0045.cpp': ((0x216214, 0x21629c),),
    'unit_0080.cpp': ((0x300f9c, 0x300fd4), (0x301248, 0x301270)),
}


def gate(reg, queue=False):
    address = f'c.r[{reg}].w[0]' + (f' - {OWNER}queue_offset' if queue else '')
    return f'{OWNER}admission({address})'


def edits(src, lo, hi, begin, end, new):
    old = block(src, lo, hi)
    if old.count(begin) != 1 or old.count(end) != 1:
        raise ValueError(f'battle admission instruction drift at {lo:#x}')
    index = old.index(begin)
    after = old.index(end, index + len(begin))
    return replace_once(src, old, old[:index] + new + old[after:])


def leaf_call(span, pc):
    addr = f'c.pc = 0x{pc:08X}u'
    calls = [line for line in span.splitlines(keepends=True) if addr in line]
    if len(calls) != 1:
        raise ValueError(f'battle admission service drift at {pc:#x}')
    return calls[0]


def authored_flags(src, unit):
    if unit == 'unit_0024.cpp':
        for lo, hi, method in ((0x190560, 0x190598, 'show_initiative'), (0x190c30, 0x190c70, 'allow_interrupt')):
            src = replace_body(src, lo, hi, f'''L_{lo:08X}:
    set32(c.r[11], ld32({OWNER}battle_pointer));
    set32(c.r[12], c.r[5].w[0] + (c.r[6].w[0] << 2));
    {gate(11)}.{method}((ld8(c.r[12].w[0] + 4u) & 1u) != 0);
    c.budget -= 6;
    goto L_00191360;
''')
    elif unit == 'unit_0033.cpp':
        src = edits(src, 0x1ce254, 0x1ce27c, '    c.r[14].sd[0]', '    c.r[4].sd[0]',
                    f'    {gate(18)}.show_initiative(true);\n')
    elif unit == 'unit_0034.cpp':
        old = block(src, 0x1d2fac, 0x1d3000)
        stop = old.index('    c.r[15].sd[0] = static_cast<std::int32_t>(0x000C0000u);')
        src = replace_once(src, old, old[:stop] +
                           f'    {gate(14)}.set_song_action(true);\n    c.budget -= 2;\n    goto L_001D302C;\n')
    elif unit == 'unit_0035.cpp':
        src = edits(src, 0x1d537c, 0x1d53cc,
                    '    c.r[15].sd[0] = static_cast<std::int32_t>(0x000C0000u);',
                    '    set32(c.r[4], ld32((c.r[18].w[0] + 15824u)));',
                    f'    {gate(13)}.set_song_action(false);\n')
    elif unit == 'unit_0045.cpp':
        src = edits(src, 0x216214, 0x21629c,
                    '    c.r[15].sd[0] = static_cast<std::int32_t>(0x000C0000u);',
                    '    set32(c.r[13], ld32((c.r[13].w[0] + 15824u)));',
                    f'    {gate(14)}.set_song_action(true);\n')
    elif unit == 'unit_0080.cpp':
        src = edits(src, 0x300f9c, 0x300fd4,
                    '    c.r[15].sd[0] = static_cast<std::int32_t>(0x000C0000u);',
                    '    c.r[16].d[0] = ld64',
                    f'    {gate(13)}.allow_interrupt(false);\n')
        src = edits(src, 0x301248, 0x301270,
                    '    c.r[15].sd[0] = static_cast<std::int32_t>(0x000C0000u);',
                    '    c.r[19].d[0] = 0ull',
                    f'    {gate(14)}.allow_interrupt(true);\n')
    else:
        for lo, hi, reg, after in (
            ((0x1dfb14, 0x1dfb44, 14, '    c.budget -= 8;'),) if unit == 'unit_0037.cpp' else
            ((0x1e10a8, 0x1e10e8, 14, '    c.budget -= 7;'),
             (0x1e1130, 0x1e1180, 14, '    c.budget -= 9;'))
        ):
            src = edits(src, lo, hi,
                        '    c.r[15].sd[0] = static_cast<std::int32_t>(0x000C0000u);', after,
                        f'    c.r[15].d[0] = {gate(reg)}.song_action();\n')
    return src


def turn_gate(src):
    old = block(src, 0x1e6a00, 0x1e6a98)
    restore = old[old.index('    c.r[16].d[0] = ld64((c.r[29].w[0]));'):]
    src = replace_body(src, 0x1e6a00, 0x1e6a98,
                       f'L_001E6A00:\n    {initiative.timeline(16)}.clear_gauge();\n'
                       f'    {OWNER}start_admission(c.r[16].w[0]);\n' + restore)

    p = block(src, 0x1e6cd8, 0x1e6d28)
    src = replace_once(src, p, p.replace(
        'c.r[15].d[0] = ld64((c.r[5].w[0] + 2608u));\n    c.r[15].d[0] = c.r[15].d[0] & 1ull;',
        f'c.r[15].d[0] = {gate(5, queue=True)}.initiative_visible();'))
    old = block(src, 0x1e6e54, 0x1e6eb0)
    prompt = old[old.index('    c.r[4].d[0] = c.r[19].d[0] + 0ull;'):]
    src = replace_body(src, 0x1e6e54, 0x1e6eb0,
                       f'L_001E6E54:\n    if (!{OWNER}show_interrupt(c.r[16].w[0])) goto L_001E6EB0;\n'
                       + prompt)

    abort = block(src, 0x1e75d8, 0x1e7614)
    src = replace_once(src, abort, abort.replace(
        'if (c.r[15].d[0] == 0ull) { c.r[14].d[0] = ld64((c.r[17].w[0] + 2608u));  goto L_001E7614; }',
        'if (c.r[15].d[0] == 0ull) goto L_001E7614;'))
    portrait = leaf_call(block(src, 0x1e7660, 0x1e766c), 0x1d82dc)
    src = replace_body(src, 0x1e7614, 0x1e7698, f'''L_001E7614:
    set32(c.r[2], {OWNER}admit_interrupt(c.r[17].w[0]));
    if (!c.r[2].w[0]) goto L_001E768C;
    c.r[16].d[0] = c.r[2].d[0];
    c.budget -= 3;
{portrait}L_001E766C:
    {OWNER}schedule_interrupt(c.r[17].w[0], c.r[16].w[0], c.r[2].sw[0]);
L_001E768C:
    {gate(17, queue=True)}.finish_admission();
''')
    order = initiative.timeline(17)
    src = replace_body(src, 0x1e7698, 0x1e76c8, f'''L_001E7698:
    {OWNER}choose_ready(c.r[17].w[0]);
    if ({order}.acting() >= 0) {{
        {order}.place_icons(false, false);
        goto L_001E76F8;
    }}
    {OWNER}tick(c.r[17].w[0]);
''')
    src = replace_body(src, 0x1e7a4c, 0x1e7a7c, '')
    src = replace_body(src, 0x1e7a84, 0x1e7b18,
                       initiative.leaf(0x1e7a84, f'c.r[2].d[0] = {OWNER}observe_interrupt(c.r[4].w[0]);'))
    return src


def instrument(src, unit):
    if unit not in UNITS:
        raise ValueError(f'unknown battle admission unit {unit}')
    transformed = turn_gate(src) if unit == 'unit_0039.cpp' else authored_flags(src, unit)
    retired_offset = 2608 if unit == 'unit_0039.cpp' else 22800
    for first, last in UNITS[unit]:
        if f'+ {retired_offset}u)' in block(transformed, first, last):
            raise ValueError(f'guest battle admission remains live in {unit} at {first:#x}')
    return SOURCE + transformed
