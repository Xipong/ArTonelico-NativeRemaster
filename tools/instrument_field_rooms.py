"""Bind native Type 29 room ownership to its retail authors and consumers."""

import re

from instrument_scene_units import block, sha

OWNER = 'ps2::at1_field_rooms::'
ROOMS = OWNER + 'rooms'

SPANS = {
    'unit_002B.cpp':(
        (0x1aed8c,0x1aedb8,'0acd2966249489725e92bf1dd3210f39641735b9e59d381aad926bf46fb4f5c3',
         'a0699465dc4fccdd63b8c502814a170bcaec20390632b2c8650d9b8994a0f2c4'),
        (0x1afba8,0x1afc28,'1ef42b1e6ba47eaa1f0b1bfb2cef47bb6d1ae547794423fde4af048c3a5cec41',
         'af1c96146bb6eab572c670004fd1213f564778b86fd2efc9dbce905e523e1958'),
        (0x1afc28,0x1afc98,'57329825f85356c4d4760235a9413ae68230a2b17433d5e9a63b1afa12f4f82d',
         '92e9d546553cebce9ac498f1f0ba6cd4e5a0c1f16073867de6669c24c71ab76b'),
        (0x1afc98,0x1afcf0,'3826a24407cb272c08907511560a4197391fc438c3a94105df4a3b648893a428',
         '88768000d25184f80e0370fc0214d449836c2035eef66ff212d271c0f65559ec'),
        (0x1afd74,0x1afdcc,'1c3674026de840494d1a9663e0dafbc01fc1e00fe9c3c2b55ce34a4939c49630',
         'e5bf5b6c510803aeb12e964614dcfb52d0b6786231f3157ae81fdd007faf92a9'),
    ),
    'unit_002C.cpp':(
        (0x1b03ac,0x1b03d4,'f5418d5e7579373bdd1e065e9e981a170ff43a2c6adc03b5f77e4e00b9f717a3',
         'c02a5fddea9fd6e1cf8111d67bc2a0081b02dffdf1e6d34703237c2dc92be309'),
        (0x1b04cc,0x1b0768,'f42e27b419babfda46bfc87f2ae2f4edbd88104e4fcc595e25f5b5cf7859b3bb',
         '3ad67d2272a6d6ea4d83e26e6833f34753ea4d3cf4b66e43ec254423ef75db67'),
    ),
    'unit_002E.cpp':(
        (0x1b8918,0x1b8a80,'7f820b00f3083da2c71ea9768c884c76398073df9c98622478147776e8cd369a',
         'b684cfd34ab2c225b3fd3b2ea25d1b9966e90d478375d8cc633e8653eff6bbc4'),
    ),
    'unit_0018.cpp':(
        (0x160e18,0x160f0c,'a99030eea00c40540c20de9c85e8a92531d065b292c98253bb4c04f3075da867',
         'bbfe65c32c2656a6df91fee1986a4b6980ceced569f89847fc4481528e4c3e84'),
    ),

}


def verify(source, owner, image):
    for lo, hi, aot, elf in SPANS[owner]:
        if (sha(block(source, lo, hi).encode()) != aot or
                (image is not None and sha(image.read(lo, hi-lo)) != elf)):
            raise ValueError(f'field room source drift at {lo:#x}')


def replace_once(source, old, new):
    if source.count(old) != 1:
        raise ValueError('field room instruction binding changed')
    return source.replace(old, new, 1)


def replace_body(source, lo, hi, new):
    old = block(source, lo, hi)
    old_labels = set(re.findall(r'^L_[0-9A-F]{8}(?=:)', old, re.M))
    live_labels = set(re.findall(r'^L_[0-9A-F]{8}(?=:)', new, re.M))
    source = replace_once(source, old, new)
    for retired in old_labels-live_labels:
        source = re.sub(rf'^    case \d+u: goto {retired};\n', '', source, flags=re.M)
        if re.search(rf'\bgoto {retired};', source):
            raise ValueError(f'field room continuation remains reachable at {retired}')
    return source


def instrument_lifetime(source):
    source = replace_body(source, 0x1aed8c, 0x1aedb8,
        f'L_001AED8C:\n    {ROOMS}.clear();\n'
        '    c.r[14].d[0] = 0ull;\n'
        '    set32(c.r[13], 0xD11E20u);\n'
        '    c.r[15].d[0] = 0ull;\n'
        '    c.budget -= 4;\n')
    old = block(source, 0x1afba8, 0x1afc28)
    prologue = old[:old.index('    c.r[14].d[0] = 0ull')]
    allocation = old[old.index('    { c.r[31].sd[0] = static_cast<std::int32_t>(0x001AFBECu)'):
                     old.index('L_001AFC04:')]
    return_code = old[old.index('L_001AFC14:'):]
    allocation = replace_once(allocation,
        'st32((c.r[16].w[0] + 8u), c.r[2].w[0]);',
        'c.r[16].d[0] = c.r[2].d[0];')
    allocation = replace_once(allocation,
        '    { const bool t = 0ull == 0ull; set32(c.r[2], ld32((c.r[16].w[0] + 8u)));  if (t) { goto L_001AFC14; } }\n',
        f'    {ROOMS}.publish(c.r[16].w[0]);\n'
        '    c.r[2].d[0] = c.r[16].d[0];\n'
        '    goto L_001AFC14;\n')
    native = (prologue +
        f'    if ({ROOMS}.size()=={OWNER}Rooms::max_rooms) {{\n'
        '        c.r[2].d[0] = 0ull;\n'
        '        goto L_001AFC14;\n'
        '    }\n'
        '    set32(c.r[4], 16u);\n'
        '    c.budget -= 8;\n' +
        allocation + return_code)
    source = replace_body(source, 0x1afba8, 0x1afc28, native)

    old = block(source, 0x1afc28, 0x1afc98)
    new = replace_once(old,
        '    set32(c.r[15], c.r[17].w[0] << 2);\n'
        '    set32(c.r[15], c.r[15].w[0] + c.r[18].w[0]);\n'
        '    set32(c.r[16], c.r[15].w[0] + 112u);\n'
        '    set32(c.r[4], ld32((c.r[16].w[0] + 8u)));',
        f'    set32(c.r[16], {ROOMS}.address(c.r[17].w[0]));\n'
        '    c.r[4].d[0] = c.r[16].d[0];')
    new = replace_once(new, 'set32(c.r[4], ld32((c.r[16].w[0] + 8u)));',
                       'c.r[4].d[0] = c.r[16].d[0];')
    new = replace_once(new, '    c.budget -= 2;\n    { c.r[31].sd[0] = static_cast<std::int32_t>(0x001AFC68u);',
                       f'    {ROOMS}.retire(c.r[17].w[0]);\n'
                       '    c.budget -= 2;\n    { c.r[31].sd[0] = static_cast<std::int32_t>(0x001AFC68u);')
    new = replace_once(new, 'c.r[15].d[0] = c.r[17].sd[0] < 2048ll ? 1ull : 0ull;',
                       f'c.r[15].d[0] = c.r[17].w[0] < {ROOMS}.size();')
    new = replace_once(new, 'st32((c.r[16].w[0] + 8u), 0u);', '')
    new = replace_once(new, 'L_001AFC84:\n', f'L_001AFC84:\n    {ROOMS}.clear();\n')
    source = replace_once(source, old, new)

    # The former per-room service hook 1B8910 was empty.
    source = replace_body(source, 0x1afc98, 0x1afcf0,
        'L_001AFC98:\n    c.budget -= 2;\n    c.pc = c.r[31].w[0];\n    return;\n')

    old = block(source, 0x1afd74, 0x1afdcc)
    return replace_once(source, old, replace_once(old,
        'set32(c.r[16], ld32((c.r[15].w[0] + 120u)));',
        f'set32(c.r[16], {ROOMS}.address(c.r[17].w[0]));'))


def instrument_events(source):
    old = block(source, 0x1b03ac, 0x1b03d4)
    call = old[old.index('    c.budget -= 2;\n    { c.r[31].sd[0]'):]
    new = (
        'L_001B03AC:\n'
        f'    switch ({OWNER}select_ordered_room(c)) {{\n'
        f'    case {OWNER}OrderedRoom::end:\n'
        '        c.r[16].d[0] = ld64(c.r[29].w[0]);\n'
        '        goto L_001B03E4;\n'
        f'    case {OWNER}OrderedRoom::skip: goto L_001B03D4;\n'
        f'    case {OWNER}OrderedRoom::candidate: break;\n'
        '    }\n' + call)
    source = replace_once(source, old, new)
    return replace_body(source, 0x1b04cc, 0x1b0768,
        f'L_001B04CC:\n    {ROOMS}.set_active(c.r[4].sd[0],std::nullopt,(c.r[5].w[0]&1u)!=0);\n'
        '    c.budget -= 9;\n    c.pc = c.r[31].w[0];\n    return;\n'
        f'L_001B0528:\n    {ROOMS}.set_active(c.r[4].sd[0],c.r[5].sd[0],(c.r[6].w[0]&1u)!=0);\n'
        '    c.budget -= 9;\n    c.pc = c.r[31].w[0];\n    return;\n'
        f'L_001B0590:\n    {ROOMS}.approach(c);\n    return;\n')


def instrument_depth(source):
    old = block(source, 0x1b8918, 0x1b8a80)
    body = '    set32(c.r[15], ld32((c.r[4].w[0] + 40u)));\n    c.r[15].d[0] = c.r[15].d[0] & 256ull;'
    if old.count(body) != 2:
        raise ValueError('field room depth admission drift')
    new = old.replace(body, f'    set32(c.r[15], {OWNER}visible_to_source(c.r[4].w[0]) ? 256u : 0u);')
    return replace_once(source, old, new)


def instrument_rejection(source):
    for lo, hi, depth in ((0x160e18,0x160e74,'true'), (0x160e74,0x160f0c,'false')):
        body = block(source, lo, hi)
        new = replace_once(body, 'set32(c.r[16], ld32((c.r[5].w[0] + 12u)));',
            f'set32(c.r[16], {ROOMS}.first_rejected(c.r[5].w[0],{depth},c.r[4].w[0]));')
        new = new.replace('set32(c.r[16], c.r[16].w[0] + 48u);',
                          f'set32(c.r[16], {ROOMS}.next_rejected(c.r[16].w[0]));')
        source = replace_once(source, body, new)
    return source


def instrument(source, owner, image=None, verify_text=True):
    if verify_text:
        verify(source, owner, image)
    transform = {'unit_002B.cpp':instrument_lifetime, 'unit_002C.cpp':instrument_events,
                 'unit_002E.cpp':instrument_depth, 'unit_0018.cpp':instrument_rejection}[owner]
    return '#include "at1_field_rooms.hpp"\n' + transform(source)
