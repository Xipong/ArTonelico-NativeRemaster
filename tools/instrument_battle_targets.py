"""Bind the native target plan to battle allocation, action planning and effects."""

import re

from aot_stage import source_block as block, replace_once

OWNER = 'ps2::at1_battle_targets::'
SOURCE = '#include "at1_battle_targets_source.hpp"\n'

UNITS = ('unit_0033.cpp', 'unit_0034.cpp', 'unit_0037.cpp', 'unit_0038.cpp',
         'unit_007D.cpp', 'unit_0080.cpp', 'unit_0081.cpp')


def replace_body(source, lo, hi, new):
    old = block(source, lo, hi)
    old_labels = set(re.findall(r'^L_[0-9A-F]{8}(?=:)', old, re.M))
    live_labels = set(re.findall(r'^L_[0-9A-F]{8}(?=:)', new, re.M))
    source = replace_once(source, old, new)
    retired = old_labels - live_labels
    if retired:
        pattern = r'^    case \d+u: goto (L_[0-9A-F]{8});\n'
        source = re.sub(pattern, lambda m: '' if m[1] in retired else m[0], source, flags=re.M)
        live = retired.intersection(re.findall(r'\bgoto (L_[0-9A-F]{8});', source))
        if live:
            raise ValueError(f'battle continuation remains reachable at {min(live)}')
    return source


def plan(reg):
    return f'{OWNER}encounter.require(c.r[{reg}].w[0])'


def replace_field(src, old, new, count=1):
    if src.count(old) != count:
        raise ValueError(f'battle target field drift: {old}')
    return src.replace(old, new)


def leaf(pc, body):
    return f'L_{pc:08X}:\n    {body}\n    {OWNER}finish(c);\n    return;\n'


def native_move(pc, axis, direction, next_pc, chord):
    return (
        f'L_{pc:08X}:\n'
        f'    c.budget -= 4;\n'
        f'    if (ld32(0xadea28u) & {chord}u) {{\n'
        + (f'        c.r[15].sd[0] = 0x00AE0000u;\n        goto L_{next_pc:08X};\n' if next_pc else
           '        c.r[2].sd[0] = 5;\n        goto L_001E297C;\n')
        + '    }\n'
        f'    c.r[2].sd[0] = static_cast<int>({plan(4)}.move({OWNER}Order::{axis}, {direction}));\n'
        f'    if (c.r[2].sd[0] == 4) goto L_001E2970;\n'
        f'    goto L_001E297C;\n'
    )


def selector(src):
    src = replace_body(src, 0x1e1a54, 0x1e2228, ''.join((
        leaf(0x1e1a54, f'{plan(4)}.clear();'),
        leaf(0x1e1ae8, f'{plan(4)}.clear_committed();'),
        leaf(0x1e1b18, f'set32(c.r[2], {OWNER}next(c.r[4].w[0], c.r[5].w[0]));'),
        leaf(0x1e1b5c, f'c.r[2].d[0] = {OWNER}build_current(c.r[4].w[0], c.r[5].sw[0]);'),
        leaf(0x1e2214, f'c.r[2].sd[0] = {plan(4)}.selected();'),
    )))
    lo, hi = 0x1e2270, 0x1e2448
    old = block(src, lo, hi)
    new = replace_field(old, 'static_cast<std::int16_t>(ld16((c.r[4].w[0] + 84u)))',
                        f'{plan(4)}.ordered({OWNER}Order::ascending_x).size()')
    for reg, count in ((4, 2), (17, 1), (18, 1)):
        new = replace_field(new, f'static_cast<std::int16_t>(ld16((c.r[{reg}].w[0] + 104u)))',
                            f'{plan(reg)}.committed().size()', count)
    for reg, plan_reg, cursor, count in ((16, 17, 18, 2), (15, 18, 17, 1)):
        new = replace_field(new, f'static_cast<std::int16_t>(ld16((c.r[{reg}].w[0] + 88u)))',
                            f'{plan(plan_reg)}.committed_at(c.r[{cursor}].w[0])', count)
    src = replace_once(src, old, new)
    src = replace_body(src, 0x1e2448, 0x1e2704, ''.join((
        leaf(0x1e2448, f'{plan(4)}.append({OWNER}Id(c.r[5].sw[0]));'),
        leaf(0x1e2468, f'c.r[2].sd[0] = {plan(4)}.committed_at(0);'),
        leaf(0x1e2470, f'{OWNER}choose_random(c.r[4].w[0], c.r[5].d[0] != 0);'),
        leaf(0x1e2594, f'c.r[2].d[0] = {OWNER}build_current(c.r[4].w[0], 6);'),
        leaf(0x1e25b0, f'c.r[2].sd[0] = {OWNER}authored_mode(std::int16_t(ld16(c.r[4].w[0])));'),
        leaf(0x1e2630, f'c.r[2].d[0] = {OWNER}automatic_team_mask(c.r[4].w[0], c.r[5].sw[0]);'),
        leaf(0x1e268c, f'{plan(4)}.focus(c.r[5].sw[0]);'),
    )))
    for lo, hi, axis, direction, fallback, chord in (
        (0x1e2784, 0x1e27d0, 'descending_z', -1, 0x1e27d0, 160),
        (0x1e2804, 0x1e285c, 'descending_z', 1, 0x1e285c, 160),
        (0x1e2890, 0x1e28dc, 'ascending_x', -1, 0x1e28dc, 80),
        (0x1e2914, 0x1e2970, 'ascending_x', 1, None, 80),
    ):
        src = replace_body(src, lo, hi, native_move(lo, axis, direction, fallback, chord))
    return src


def direct_build(src, continuation, actor, mode, guest_plan='c.r[4].w[0]'):
    call = (rf'^    {{ c.r\[31\]\.sd\[0\] = static_cast<std::int32_t>\(0x{continuation:08X}u\); '
            r'[^\n]+else \{ c.pc = 0x001E1B5Cu; return; \} [^\n]+\n')
    new = f'    c.r[2].d[0] = {OWNER}build({guest_plan}, {mode}, {actor});\n'
    src, count = re.subn(call, new, src, flags=re.M)
    if count != 1:
        raise ValueError(f'battle target build caller drift at {continuation:#x}')
    return src


def instrument(src, unit):
    if unit == 'unit_0033.cpp':
        src = replace_once(src, '    st32((c.r[15].w[0] + 15824u), c.r[2].w[0]);\n',
                           f'    {OWNER}begin(c.r[2].w[0]);\n'
                           '    st32((c.r[15].w[0] + 15824u), c.r[2].w[0]);\n')
        src = replace_once(src, 'L_001CE6B4:\n',
                           f'L_001CE6B4:\n    {OWNER}encounter.end(ld32({OWNER}battle_pointer));\n')
    elif unit == 'unit_0038.cpp':
        src = selector(src)
    elif unit == 'unit_0034.cpp':
        src = direct_build(src, 0x1d1374, 'c.r[17].w[0]', 'c.r[5].sw[0]', 'c.r[16].w[0]')
    elif unit in ('unit_0037.cpp', 'unit_007D.cpp'):
        different_base = f'{OWNER}encounter.require(c.r[14].w[0] + 0x4e70u)'
        src = replace_once(src, 'static_cast<std::int16_t>(ld16((c.r[14].w[0] + 20184u)))',
                           different_base + '.committed().size()')
        if unit == 'unit_0037.cpp':
            src = replace_once(src, 'static_cast<std::int16_t>(ld16((c.r[14].w[0] + 20164u)))',
                               different_base + f'.ordered({OWNER}Order::ascending_x).size()')
        else:
            src = direct_build(src, 0x2f6540, 'ld32(c.r[18].w[0] + 16u)', '7')
    elif unit == 'unit_0080.cpp':
        src = direct_build(src, 0x301578, 'c.r[19].w[0]', 'c.r[17].sw[0]')
    elif unit == 'unit_0081.cpp':
        src = direct_build(src, 0x305324, 'c.r[19].w[0]', 'c.r[2].sw[0]')
    else:
        raise ValueError(f'unknown battle target unit: {unit}')
    return SOURCE + src
