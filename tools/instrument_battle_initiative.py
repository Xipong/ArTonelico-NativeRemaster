"""Move the retail battle turn and initiative lane to encounter ownership."""

import re
from aot_stage import source_block as block, replace_once

OWNER = 'ps2::at1_battle_initiative::'
SOURCE = '#include "at1_battle_initiative_source.hpp"\n'

UNITS = ('unit_0039.cpp',)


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


def timeline(reg=4):
    return f'{OWNER}timeline(c.r[{reg}].w[0])'


def leaf(pc, body):
    return (f'L_{pc:08X}:\n    {body}\n'
            '    c.budget -= 2;\n    c.pc = c.r[31].w[0];\n    return;\n')


def authored_actions(src):
    # Keep every pause/menu/command/force branch of 1E7598 and 1E7A84.
    # Their current-turn selections no longer read the source reservation.
    for lo, hi in ((0x1e7598, 0x1e7710), (0x1e7a4c, 0x1e7b18)):
        old = block(src, lo, hi)
        new = old
        for reg in (4, 17):
            new = new.replace(f'ld32((c.r[{reg}].w[0] + 836u))',
                              f'{timeline(reg)}.acting()')
        src = replace_once(src, old, new)
    return src


def icon_lane(src):
    src = replace_once(src, '    st32((c.r[16].w[0] + 840u), c.r[15].w[0]);\n',
                       f'    {timeline(16)}.clear_gauge();\n')
    prefix = block(src, 0x1e6a98, 0x1e6abc).split('    c.r[16].d[0] = 0ull')[0]
    original_init = block(src, 0x1e6ac4, 0x1e6af0)
    widget_init = original_init[original_init.index('    set32(c.r[16], c.r[17].w[0] + 848u);'):]
    src = replace_body(src, 0x1e6a6c, 0x1e6af0,
                       prefix + f'    {timeline(17)}.reset();\n' + widget_init)
    prefix = block(src, 0x1e6b34, 0x1e6b94).split('    set32(c.r[15], ld32')[0]
    src = replace_body(src, 0x1e6b34, 0x1e6cb4,
                       prefix + f'    {timeline()}.advance_icons();\n')

    start = block(src, 0x1e6d28, 0x1e6d50)
    lane = timeline(16)
    src = replace_once(src, start, f'''L_001E6D28:
    c.r[17].d[0] = 0;
    if (!{lane}.size()) goto L_001E6E44;
''')
    projected = block(src, 0x1e6d50, 0x1e6e44)
    draw_icon = next(s for s in projected.splitlines() if 'c.pc = 0x0017FD24u' in s)
    draw_image = next(s for s in projected.splitlines() if 'c.pc = 0x00119060u' in s)
    row = f'{lane}.row(c.r[17].w[0]).icon'
    src = replace_body(src, 0x1e6d50, 0x1e6e44, f'''L_001E6D50:
    if (c.r[17].w[0] >= {lane}.size()) goto L_001E6E44;
    {OWNER}icon_descriptor(c.r[16].w[0], c.r[17].w[0]);
    if (!static_cast<std::int8_t>({row}.alternate)) goto L_001E6E08;
    set32(c.r[5], 267u - {row}.x);
    set32(c.r[6], {row}.y + 16u);
    set32(c.r[4], c.r[16].w[0] + 848u);
    c.budget -= 7;
{draw_icon}
L_001E6E00:
    goto L_001E6E30;
L_001E6E08:
    set32(c.r[6], 267u - {row}.x);
    set32(c.r[7], {row}.y + 16u);
    c.r[4].d[0] = c.r[19].d[0];
    c.r[5].d[0] = 0x004a0000u;
    c.budget -= 10;
{draw_image}
L_001E6E30:
    set32(c.r[17], c.r[17].w[0] + 1u);
    if (c.r[17].w[0] < {lane}.size()) {{
        if (c.budget < 0 && preempt(c)) {{ c.pc = 0x001E6D50u | kUnwind; return; }}
        goto L_001E6D50;
    }}
''')
    return src


def operations(src):
    q, actor, value = timeline(), 'c.r[5].sw[0]', 'c.r[6].sw[0]'
    for lo, hi, bodies in (
        (0x1e6edc, 0x1e7588, (
            (0x1e6f20, f'c.r[2].d[0] = {q}.insert({actor}, {value}, c.r[7].sw[0]);'),
            (0x1e7050, f'c.r[2].sd[0] = {q}.remove({actor});'),
            (0x1e70f4, f'c.r[2].sd[0] = {q}.remove({actor}, true);'),
            (0x1e720c, f'c.r[2].sd[0] = {q}.rename({actor}, {value});'),
            (0x1e74e0, f'{OWNER}choose_ready(c.r[4].w[0]);'),
            (0x1e74f8, f'{OWNER}tick(c.r[4].w[0]);'),
        )),
        (0x1e7588, 0x1e7598, (
            (0x1e7588, f'c.r[2].sd[0] = {q}.acting();'),
            (0x1e7590, f'{q}.force({actor});'),
        )),
        (0x1e7710, 0x1e7a4c, (
            (0x1e7710, f'{OWNER}setup_order(c.r[4].w[0]);'),
            (0x1e7934, f'c.r[2].sd[0] = {q}.retime({actor}, {value}, false);'),
            (0x1e799c, f'c.r[2].sd[0] = {q}.retime({actor}, {value}, true);'),
            (0x1e7a0c, f'c.r[2].sd[0] = {q}.time({actor});'),
        )),
        (0x1e7b18, 0x1e7ddc, (
            (0x1e7b18, f'{q}.complete({actor});'),
            (0x1e7b58, f'c.r[2].sd[0] = {q}.actions({actor});'),
            (0x1e7b98, f'{q}.place_icons(true, c.r[5].d[0] != 0);'),
            (0x1e7bf4, f'{q}.place_icons(false, c.r[5].d[0] != 0);'),
            (0x1e7c4c, f'{q}.start_forced_icon();'),
            (0x1e7c6c, f'{q}.preview({actor});'),
            (0x1e7d68, f'{q}.mark({actor});'),
            (0x1e7da4, f'{q}.clear_marks();'),
        )),
    ):
        src = replace_body(src, lo, hi, ''.join(leaf(pc, body) for pc, body in bodies))
    return src


def instrument(src, unit):
    return SOURCE + operations(authored_actions(icon_lane(src)))
