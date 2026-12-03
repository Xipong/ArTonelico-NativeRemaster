"""Move the retail battle turn and initiative lane to encounter ownership."""

from instrument_field_rooms import replace_body, replace_once
from instrument_scene_units import block, sha

OWNER = 'ps2::at1_battle_initiative::'
SOURCE = '#include "at1_battle_initiative_source.hpp"\n'

SPANS = {
    'unit_0033.cpp': (
        (0x1cde10, 0x1cde2c, 'ae47e3d9b962a4d33144ced9c1e8aec889c9e40ae865ea1a96c1af8c1f72c9b9', '60b2f2b22c52eee226c3b6eb2b24886fc8b3ae35ab0157d499dee6285449cd06'),
        (0x1ce6b4, 0x1ce6bc, 'b5425dc3ab9c6d01bec12d87c043dde2776958a3099c489e6c84d08dad825882', '4683089b4707a195018d23453419dbdf5218c98003ecea524d8a8ad7c4023cb7'),
    ),
    'unit_0039.cpp': (
        (0x1e69ec, 0x1e7ddc, '163d4c4114b3c51ad64eec09a39e978d62a2ac642566ff11065b65355a35692f', '53c8f6eead1fe2ced5910a22712bc2f3352b26f3d1a0f0e14d27de861a56181c'),
    ),
    'unit_0034.cpp': (
        (0x1d3710, 0x1d3778, 'fa4c9d6e0be56d2bb91f7ea7cf1a371bccf087781f72dbbba5750ff1fdaffb02', '3ffd5e8c01a662b86aada1e08c298c5f945c7981b2a9ca3caa2a43a0fdf7e13b'),
        (0x1d385c, 0x1d38b0, '014a1be5f99654356e448687acb672ec0a86414f5324c9c58f251a8bd3095f14', '6997990227d081beeae1bdfc2190b84907c41054c6fa97c3211d275d9451585b'),
    ),
    'unit_0035.cpp': (
        (0x1d73e4, 0x1d759c, 'e7b073df2e734ff6b3af3438f2676d22b1375507b63dbeb670dd723fac712140', '41745de7fba4b72a83b52815ef5019edd18e3717b9f796e84baddf11b5f7ed82'),
    ),
    'unit_0044.cpp': (
        (0x213560, 0x213570, '6051f2c0e3824f819a08272be9e32143f855d5618258493e92d62330d7eb4e1a', '9a02471d4e5058ac4635bb5555f2207d183204bd11582b2c61de31655c24ce57'),
    ),
    'unit_0021.cpp': (
        (0x1848cc, 0x1848f4, '8128566200d8c639e7c2997dbae222ced185501f9d26fc9a1fd2ae1ae155d70d', '4ed99f1f2c66a68b9bf9a3812108cbefdab60551d9dad54e21eab16c11571285'),
        (0x1848f4, 0x18491c, 'f34ce67a22ab504adc9b2441a13d9003579a79f3e634101b6b4eed9a464ffc34', '9f941e46586c6457b17f586b6fff4920eca8a6973872567314753d337598373c'),
        (0x18491c, 0x184944, 'c1cfbc9bd2db16682801f72be6d1593a7eb018576e39cbec6653a728cd7ebfb5', '5cdd5a349d2c0778042170239c66f3c977ebbd213be3bc34e5349f0ca963b472'),
        (0x184944, 0x18496c, 'edc854f375d4d467044086e23ea80fe2439b6747f107dbd3e572b0bb5f8f8140', '348d2d8bf29db0ef418f9b42abbf91fc73e0b933b0eef69dab4779e84a6a1108'),
    ),
    'unit_00B4.cpp': (
        (0x3d0538, 0x3d0588, '50ea348d4640138e2462e5266ebab320ae1fea7dd8c3195699649229188b0884', '19be03e28e608d16b165896dcc70060ee8e7fece72de9a9d128bca951ee0adc3'),
    ),
    'unit_00B5.cpp': (
        (0x3d5f00, 0x3d5f58, 'c4a8dd91d50552d2d4f1600126f34e2b8a7dea5e56396cfce222a39881919204', '39c790190520744cef965f8527e1e3a6460cd7131b6f67381963066b1905cebd'),
    ),
}

UNITS = ('unit_0033.cpp', 'unit_0039.cpp')


def verify(files, image):
    for unit, spans in SPANS.items():
        src = files[unit].decode()
        for lo, hi, aot, elf in spans:
            if sha(block(src, lo, hi).encode()) != aot or sha(image.read(lo, hi-lo)) != elf:
                raise ValueError(f'battle initiative source drift at {lo:#x}')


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
    if unit == 'unit_0033.cpp':
        begin = '    ps2::at1_battle_targets::begin(c.r[2].w[0]);\n'
        end = '    ps2::at1_battle_targets::encounter.end(ld32(ps2::at1_battle_targets::battle_pointer));\n'
        src = replace_once(src, begin, begin + f'    {OWNER}encounter.begin(c.r[2].w[0]);\n')
        src = replace_once(src, end, f'    {OWNER}encounter.end(ld32({OWNER}battle_pointer));\n' + end)
    elif unit == 'unit_0039.cpp':
        src = operations(authored_actions(icon_lane(src)))
    else:
        raise ValueError(f'unknown battle initiative unit {unit}')
    return SOURCE + src
