"""Bind battle turn admission and the Reyvateil interrupt to their native owner."""

import instrument_battle_initiative as initiative
from instrument_field_rooms import replace_body, replace_once
from instrument_scene_units import block, sha

OWNER = 'ps2::at1_battle_initiative::'
SOURCE = '#include "at1_battle_admission_source.hpp"\n'

SPANS = {
    'unit_0024.cpp': (
        (0x190560, 0x190598, '99c718987bc3b027a938d8fdb4caecf2c96c9c35791fbfa2d0f0782c251faa56', 'a3c17f00afbb5a236a234f17840aafe82adb6beea1cdf62ce4fc03fca169c30f'),
        (0x190c30, 0x190c70, '3bf166a7b3c83c35b8f2e808c7dd75b8daf19e704a909e0609e8f1d82cc7eb2f', 'fce772053ae1627f108ebfebc7d93a94916a0093e593899b9c21e1dd3ca82a7a'),
    ),
    'unit_0033.cpp': (
        (0x1ce254, 0x1ce27c, 'e3fe59fd73448b5529f2d231bf0c02f5f0827224413c5b1883e45912b02fd5de', '420da247fd89c678892c2e914c717fcf2b81e05f4ab54493299fc2c616cf3c4a'),
        (0x1cf678, 0x1cf6d0, '9723894f660f153a47e1baaee6d4118fff4cd3badecf7dca32fcff600ca84453', '394e2e39194723b2015a57e622c8703e4918295d828f2dd09a1b1e9308d9efb7'),
        (0x1cf8b4, 0x1cf918, '8348289025fd8376e4d19484a7d93020024e548f138f80463ab1c2173edf2251', 'd57cf5da829c865493b59aed6f78a6ccfa7cc28e2d7b26f54b0423c3e28d6d14'),
    ),
    'unit_0034.cpp': (
        (0x1d2fac, 0x1d3000, '95ce04f7d367781e984fa403ec2dc415c65614f714346eb1dbf7533cf8d7b236', 'a9420560ae1abb3af627dda0a8234416f9b3646e9214019eceeecf59b819410f'),
        (0x1d354c, 0x1d35dc, '6997276cbd02747f3d80079bebd53556c8290cef08642176608aa448c43ef683', '75ac40621140f54e3e3cb785a06cb57d33f66d1743c22e8a566a267a161fd46b'),
    ),
    'unit_0035.cpp': (
        (0x1d537c, 0x1d53cc, 'a25554f4bc2d58944015c758d6e41dc45b59cdf18252a830ba5a7040ffbbee64', '850898c22a4925349f0d67dc9253a4ea5e22dbbb740047e26f499a343113956f'),
    ),
    'unit_0037.cpp': (
        (0x1dfb14, 0x1dfb44, 'ab1179b7e79006636847f822bc03867b2b680b89e3ab39a579518ff95b9040ab', 'd24bc21246fe9778cf047d43991d00f4cfda0e22a34b380e6c79aa49a69a3185'),
    ),
    'unit_0038.cpp': (
        (0x1e10a8, 0x1e10e8, '6f533e63a89cfeaeecbc8109611f614747ae311d38f6a4c6115c71cc4b5a471e', '15e91dd795deccb2f5f8d8cb2b3cf972ab35780a252482b1999acb4482b55495'),
        (0x1e1130, 0x1e1180, '9561a488a05c44dd71ad4681caa47c7b7bbd5ebddcff11e4e13fbd31896af6e6', '01eb950b1b936fe7dc77282b69066d53fc78e21e42359bbe998ebf576411519b'),
    ),
    'unit_0039.cpp': initiative.SPANS['unit_0039.cpp'],
    'unit_0045.cpp': (
        (0x216214, 0x21629c, 'f90b3a27115e1ee0653a4b39e7d723d81a6205aea439fbec987ab0f1f3266234', '4ca730af536ce1b4eb77c34188e45d83e8568e45b2038aef771c2e0e15c32b2b'),
    ),
    'unit_0080.cpp': (
        (0x300f9c, 0x300fd4, 'cf6f198c3649fe66eb6ff601fcda9701ab7340bdf4745730685e770e976e440c', '30025a326d136d417e2cd7aa3928ed86766ccd28bf9c1702ae41e44b995f33cf'),
        (0x301248, 0x301270, '8a4aad8ba88aa970f5d8afb391c7868eae7ebf6e416a5706f8edae854fcb8a18', 'efeb330417a52af35625e8eb6da3ee8b1702e47be3676ca0b7e0a5da04dde408'),
    ),
}


def verify(files, image):
    for unit, spans in SPANS.items():
        src = files[unit].decode()
        for lo, hi, aot, elf in spans:
            if sha(block(src, lo, hi).encode()) != aot or sha(image.read(lo, hi-lo)) != elf:
                raise ValueError(f'battle admission source drift at {lo:#x}')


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
    if unit not in SPANS:
        raise ValueError(f'unknown battle admission unit {unit}')
    transformed = turn_gate(src) if unit == 'unit_0039.cpp' else authored_flags(src, unit)
    retired_offset = 2608 if unit == 'unit_0039.cpp' else 22800
    for first, last, *_ in SPANS[unit]:
        if f'+ {retired_offset}u)' in block(transformed, first, last):
            raise ValueError(f'guest battle admission remains live in {unit} at {first:#x}')
    return SOURCE + transformed
