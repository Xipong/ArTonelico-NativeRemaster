"""Replace both retail HiP texture list authors with native asset ownership.

Composed by the resource stage. The game retains its small plugin state and
allocator/error ABI; image preparation, list construction, queue submission and
retirement belong to at1_hip_textures. No graphics packet is synthesized there.
"""
from __future__ import annotations

import hashlib
import re
import struct

ELF_SHA256 = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
SPANS = (
    ('unit_0013.cpp', 0x14f1b0, 0x14f1f0,
     '3bafbe2e5c1dce50d312a59665e9e491406b0232373383ca61b4b46423c886e0',
     '91e4e38292bfcd198c3bdac5095fcadb0956cfa7e6435cb7f2000379681d81b5'),
    ('unit_0013.cpp', 0x14f380, 0x14f3c0,
     'c160e6af050dd15ff7ca9d76d50c94275819581b48b875c6df0fdf22e1963d5f',
     '77802e7dea25d380aa193c0e11957f8099ac457b3af9225c1aac21c3cadb1e93'),
    ('unit_008B.cpp', 0x32d5b8, 0x32d808,
     '6aaf72f353e830d2371f58de6570047669c6b837b81ad4866bf26cbcc33b7685',
     'b97325d4c864b1da83e82236dc9a6b77caf1752867e33c064e32226bb4de8ac6'),
    ('unit_008B.cpp', 0x32f710, 0x32fa58,
     'fec1b51580aadd4c086ac32778c200e3220dbc0dc8dd0ba7396bc928430120b4',
     '2391e6d0f88c495b6950a3a293aed99480c521147c25849b64618e214088c2b2'),
    ('unit_008D.cpp', 0x336480, 0x337098,
     '67a8432e308c96ca079ce23f3d72e5972f176808da1232f40bccc808c0e306fd',
     'a5a2c42499c01d8f4f7ca9f2e6a07b94f3ee0da3ec627a6a9590d97ee6df33f2'),
    ('unit_008E.cpp', 0x33a060, 0x33b1f0,
     'c640bbae9a443ad209bce5bcdd345e178a533d4904f5721154bb26c2153f569d',
     '6f420e51ab2561c21c9825b6c4ab4b87f8f9125c41f3d065aad523f25ab5e3c0'),
    ('unit_008E.cpp', 0x33b238, 0x33b7a8,
     'ca03f48888986b42ba0c6ffcff319fcca915323f39327ae71a1e6ff8d71b85df',
     '0bf7afecc289623af6ce4624e48a4a10db374ff7e5a3bc5b9ece264e55293ffc'),
    ('unit_008E.cpp', 0x33b9f8, 0x33bba0,
     '908a2d9ed464a4dc8a7c182314beaf306cd9b804137394d364244c7854944be1',
     '49fe07714778d701e35fbf1e12602ba7ed9fc8f4e1b15524f9fb5021a77ce95a'),
)
DATA = (
    (0x592cd0, 0x592cf0, 'b3b6c5bec739eecd113067bea40db1b2d1485e7eefe9865de98f339a3d0cd063'),
    (0xa62f40, 0xa62f50, 'b134792908b0c7882cca1d9ed13549006d0acda1042c462e4a0ce464d57afab7'),
    (0xa63030, 0xa63050, '1b23c20aec3d054e860940cd0dab39544870ca0252d428e4e285a44199a0e137'),
    (0xa634b0, 0xa634d4, 'df4d59044b823397ca46f5765e752f2a076cd24294446d2b357b2c983d353714'),
    (0xa636b0, 0xa638ac, '9a055ab7231d8d13a8e8e86a6f77bd9fd22cd7261f39dcf886c7389b24910666'),
)
CALLERS = {
    0x3364d0: (0x336e94,), 0x336c30: (0x336ea8,), 0x336f88: (0x336e58,),
    0x33a1e8: (0x33a654, 0x33a824, 0x33aca4, 0x33ad00),
    0x33a4b0: (0x33af80,), 0x33aa98: (0x33af94,), 0x33ae38: (0x33b0d0,),
    0x33b360: (), 0x336d70: (), 0x33afe8: (),
}
OWNERS = tuple(sorted({row[0] for row in SPANS}))


def sha(data):
    return hashlib.sha256(data).hexdigest()


def block(source, first, last):
    a, b = f'L_{first:08X}:\n', f'L_{last:08X}:\n'
    if source.count(a) != 1 or source.count(b) != 1 or source.index(a) >= source.index(b):
        raise ValueError('HiP texture author boundaries changed')
    return source[source.index(a):source.index(b)]


def validate_elf(data):
    if len(data) != 9974324 or sha(data) != ELF_SHA256:
        raise ValueError('native HiP textures require the pinned retail ELF')
    for _, first, last, _, expected in SPANS:
        if sha(data[first-0xff000:last-0xff000]) != expected:
            raise ValueError('HiP texture instruction proof changed')
    for first, last, expected in DATA:
        if sha(data[first-0xff000:last-0xff000]) != expected:
            raise ValueError('HiP texture static source table changed')
    callers = {entry: [] for entry in CALLERS}
    pointers = {entry: [] for entry in CALLERS}
    for i, (word,) in enumerate(struct.iter_unpack('<I', data[0x1000:len(data)//4*4])):
        address = 0x100000+i*4
        if word >> 26 == 3 and ((word & 0x3ffffff) << 2) in callers:
            callers[(word & 0x3ffffff) << 2].append(address)
        if word in pointers:
            pointers[word].append(address)
    for entry, expected in CALLERS.items():
        if tuple(callers[entry]) != expected:
            raise ValueError('HiP texture source caller census changed')
        registered = {0x336d70: [0x592cd8], 0x33afe8: [0x592ce8]}.get(entry, [])
        if pointers[entry] != registered:
            raise ValueError('HiP texture source indirect owner changed')


def validate(files, data):
    validate_elf(data)
    for name, first, last, expected, _ in SPANS:
        source = files[name].decode() if isinstance(files[name], bytes) else files[name]
        if 'hip_textures::' in source or sha(block(source, first, last).encode()) != expected:
            raise ValueError(f'HiP complete texture author changed at {first:08X}')


def prefix(data):
    return '#include "at1_hip_textures.hpp"\n'


def replace(source, first, last, handlers):
    original = block(source, first, last)
    labels = re.findall(r'^L_([0-9A-F]{8}):$', original, re.M)
    if any(f'{entry:08X}' not in labels for entry in handlers):
        raise ValueError('HiP texture native entry is missing')
    owned = ''.join(f'L_{entry:08X}:\n    {code}\n' for entry, code in handlers.items())
    retired = [label for label in labels if int(label, 16) not in handlers]
    if retired:
        owned += ''.join(f'L_{label}:\n' for label in retired)
        owned += '    ps2::hip_textures::retired_continuation();\n'
    return source.replace(original, owned, 1)


def edit(source, first, last, old, new):
    original=block(source,first,last)
    if original.count(old)!=1:
        raise ValueError('HiP texture plugin ABI changed')
    return source.replace(original,original.replace(old,new,1),1)


def instrument_unit(source, name, data):
    if name not in OWNERS or 'hip_textures::' in source:
        raise ValueError('HiP texture owner is invalid or already instrumented')
    for owner, first, last, expected, _ in SPANS:
        if owner == name and sha(block(source, first, last).encode()) != expected:
            raise ValueError('HiP texture source body changed before instrumentation')
    if name == 'unit_0013.cpp':
        source=replace(source,0x14f1b0,0x14f1f0,{
            0x14f1b0:'ps2::hip_textures::require_source();\n'
                '    set32(c.r[6],c.r[16].w[0]+4);--c.budget;goto L_0014F1F0;',
        })
        source=replace(source,0x14f380,0x14f3c0,{
            0x14f380:'ps2::hip_textures::require_source();\n'
                '    set32(c.r[4],ld32(c.r[4].w[0]));--c.budget;goto L_0014F3C0;',
        })
    elif name == 'unit_008B.cpp':
        return source
    elif name == 'unit_008D.cpp':
        source = replace(source, 0x3364d0, 0x336d70, {
            0x3364d0: 'ps2::hip_textures::prepare_embedded(c);return;',
        })
        source=edit(source,0x336d70,0x336f88,
            'if (c.r[17].d[0] != 0ull) { set32(c.r[2], ld32((c.r[18].w[0] + 28u)));  goto L_00336E1C; }',
            'if (c.r[17].d[0] != 0ull) goto L_00336E88;')
        source=replace(source,0x336e1c,0x336e88,{})
        source=edit(source,0x336d70,0x336f88,'    c.r[7].d[0] = c.r[16].d[0] + 0ull;\n','')
        source=replace(source,0x336e9c,0x336ec0,{
            0x336e9c:'if(c.r[2].d[0]) {c.r[31].d[0]=ld64(c.r[29].w[0]+80);goto L_00336F68;}\n'
                '    st32(c.r[18].w[0]+24,c.r[17].w[0]);c.budget-=4;goto L_00336F60;',
        })
        source=replace(source,0x336ec0,0x336f04,{
            0x336ec0:'set32(c.r[17],ld32(c.r[18].w[0]+24));c.budget-=3;\n'
                '    if(!c.r[17].d[0])goto L_00336F10;\n'
                '    ps2::hip_textures::enqueue(c,c.r[17].w[0]);goto L_00336F60;',
        })
        source = replace(source, 0x336f20, 0x336f50, {
            0x336f20: 'ps2::hip_textures::release(c,c.r[17].w[0]);\n'
                      '    set32(c.r[16],0x0fffffffu);goto L_00336F50;',
        })
        source = replace(source, 0x336f88, 0x337098, {})
        source=edit(source,0x336d70,0x336f88,'    st32((c.r[18].w[0] + 28u), 0u);\n','')
    else:
        source = replace(source, 0x33a1e8, 0x33afe8, {
            0x33ae38: 'ps2::hip_textures::prepare_tim2(c);return;',
        })
        source=edit(source,0x33afe8,0x33b1f0,
            'if (c.r[16].d[0] != 0ull) { set32(c.r[2], ld32((c.r[17].w[0] + 28u)));  goto L_0033B0A0; }',
            'if (c.r[16].d[0] != 0ull) goto L_0033B0C4;')
        source=replace(source,0x33b0a0,0x33b0c4,{})
        source=edit(source,0x33afe8,0x33b1f0,'    c.r[7].d[0] = c.r[21].d[0] + 0ull;\n','')
        source=edit(source,0x33afe8,0x33b1f0,
            '    { const bool t = 0ull == 0ull; st32((c.r[17].w[0] + 28u), 0u);  if (t) { goto L_0033B198; } }\n',
            '    goto L_0033B198;\n')
        source=replace(source,0x33b0ec,0x33b140,{
            0x33b0ec:'set32(c.r[16],ld32(c.r[17].w[0]+24));c.budget-=3;\n'
                '    if(!c.r[16].d[0])goto L_0033B14C;\n'
                '    ps2::hip_textures::enqueue(c,c.r[16].w[0]);goto L_0033B198;',
        })
        source=edit(source,0x33afe8,0x33b1f0,
            'if (c.r[16].d[0] != 0ull) { set32(c.r[2], ld32((c.r[16].w[0] + 16u)));  goto L_0033B15C; }',
            'if (c.r[16].d[0] != 0ull) goto L_0033B15C;')
        source = replace(source, 0x33b15c, 0x33b178, {
            0x33b15c: 'ps2::hip_textures::release(c,c.r[16].w[0]);goto L_0033B178;',
        })
        source = replace(source, 0x33b2f0, 0x33b7a8, {
            0x33b360: 'ps2::hip_textures::select_picture(c);return;',
        })
        source=edit(source,0x33afe8,0x33b1f0,'    st32((c.r[17].w[0] + 28u), 0u);\n','')
    return prefix(data)+source
