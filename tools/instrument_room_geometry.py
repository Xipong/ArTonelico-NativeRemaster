"""Transfer the live extent of an authored room object to its native owner."""

import re

from instrument_scene_units import block, sha


API = 'ps2::at1_room_geometry::'
TICK = 'ps2::at1_room_tick_source::'
INDEX = 'ps2::at1_room_volume_index::index'
PLANES = dict(zip((4, 8, 12, 16, 20, 24), ('Left', 'Near', 'Bottom', 'Right', 'Far', 'Top')))

# Selected registers hold a constructed room object throughout each span.
# Other registers include immutable descriptors and actor records with unrelated fields.
READS = {
    'unit_002E.cpp': (
        (0x1B8EA0, 0x1B8F18, (4,)),
        (0x1B9650, 0x1B9FD0, (18,)),
        (0x1BA518, 0x1BA734, (4, 18)),
        (0x1BA734, 0x1BA7F4, (18,)),
        (0x1BA858, 0x1BAC24, (2, 18, 19)),
        (0x1BAC24, 0x1BAD5C, (18, 19)),
        (0x1BAFEC, 0x1BB0FC, (16,)),
    ),
    'unit_002F.cpp': (
        (0x1BCA88, 0x1BCC60, (4,)),
        (0x1BCC60, 0x1BCF9C, (4,)),
        (0x1BD1F8, 0x1BD2EC, (4,)),
        (0x1BD2EC, 0x1BD4D4, (4,)),
        (0x1BD4D4, 0x1BD6AC, (4, 5)),
        (0x1BD6AC, 0x1BD84C, (4,)),
        (0x1BD9C4, 0x1BDA10, (4,)),
        (0x1BDB48, 0x1BDC5C, (16,)),
        (0x1BDFD8, 0x1BE210, (16,)),
        (0x1BE910, 0x1BED44, (19,)),
    ),
    'unit_0030.cpp': (
        (0x1C0848, 0x1C09AC, (19,)),
        (0x1C3798, 0x1C3DEC, (16,)),
    ),
    'unit_0031.cpp': (
        (0x1C4098, 0x1C48B4, (16, 17)),
    ),
    'unit_0032.cpp': (
        (0x1C8E94, 0x1C9140, (4,)),
        (0x1C956C, 0x1C9624, (17,)),
    ),
    'unit_007C.cpp': (
        (0x2F00D0, 0x2F02EC, (18,)),
        (0x2F02EC, 0x2F0568, (20,)),
        (0x2F0568, 0x2F0978, (17,)),
    ),
}

# Broad spans here authenticate changes to the complete author transactions
# and to the direct users outside the already bound room tick.
SPANS = {
    'unit_002E.cpp': ((0x1B8EA0, 0x1BB2F4),),
    'unit_002F.cpp': ((0x1BCA88, 0x1BCC60), (0x1BCC60, 0x1BCF9C),
                     (0x1BD1F8, 0x1BD2EC), (0x1BD2EC, 0x1BED44)),
    'unit_0030.cpp': ((0x1C0848, 0x1C09AC), (0x1C36CC, 0x1C3FA0)),
    'unit_0031.cpp': ((0x1C4000, 0x1C4B9C),),
    'unit_0032.cpp': ((0x1C8E94, 0x1C9140), (0x1C956C, 0x1C9624)),
    'unit_007C.cpp': ((0x2F00D0, 0x2F0978),),
}
DIGESTS = {
    0x1B8EA0: ('17397fea234f974e3f3202dff8fed9f1c72fbfe75adc135b5bea991a4c7a65be',
               '6ae3f9b37941b4e9b0f34e38415debdd9bc22df6b88b6416fa10debf8d6e5bc8'),
    0x1BCA88: ('d762f0619d1ae980428b434c2745e7e17ebfd6af37e04940cf58d749c3d73912',
               '5b24d65b4e1b5fe8586c6e05eb8f8a5a43552ea49963c28379640e0785639ce4'),
    0x1BCC60: ('01bce097e21a5a33fd721f9a7c8223b3bd5d8ebd343501e421b05454aebc70c7',
               '34d8678fe24cd24c81e17d5d3d52dbc0d44982680582bb5c4e3ae9bf20209d0d'),
    0x1BD1F8: ('0816704d12f54ad2b1dabdddd4622abaaf4ae8e1279f89e6c102b49cda1a2e0e',
               '19e3abde5695b357284b3f4397ec0fbf5e6940ede561c7cd312ce94e1453b7c0'),
    0x1BD2EC: ('cbb64f3f79e5b44115b97bf40865a04d37f6108a052b40f9a5773c895fe62b0b',
               '8b944666cb7e53d0c79fab6728aa97859cf23556c75d10b62695432a5527aad4'),
    0x1C0848: ('3e0cf7a98ec8dcb522c1f37d5563f97830a2b68aa32eb879cdf5417bc71656b9',
               'c616d0bca5fd3b3b541d43873a51c7b28d589bedb57b748abf8d774bba45ddd7'),
    0x1C36CC: ('75b296d951c8ce667df7048da39d0234d16fa3c56543ce67b1902a1570e5551c',
               'a92396afdb07f4d39c1abecc0b02e2ce2fccf75f6d788a951ef6a9977f0b508d'),
    0x1C4000: ('01ee42fb89b2301bdb6581ad9540fd4b957779f0cf43f095caa23ff81bf0c652',
               'f6b7d3095de1f55c1835af64751a99a1ee9278311a4e3873cd71212bc0c422ed'),
    0x1C8E94: ('3cf462447099604bd0b0dffb78ba7cd8e9342bbd0f2ce1d45ebf3ef0048e165e',
               '32996107abed2f6f8757911b29ffa13b2a256c26fbf042e7e42b697d3fea34b7'),
    0x1C956C: ('51b11ea5cf86856a872a56165775ab6ea6c32710eaec40fc1f36643843f27ba6',
               '6ba4ec9750416a926feb0117f7179c3f8b69abb9b748c769d76e337b6f64a916'),
    0x2F00D0: ('109631289b6d218178e10f5e8ca0cc952e7615005087d1678d86d34c8d20f2ff',
               'ddaf7906b8f4fa96bababf5b396bc75efd1a9761a6a5cd337f66f32e0f8e3275'),
}


def validate(files, image):
    for unit, spans in SPANS.items():
        source = files[unit].decode()
        for lo, hi in spans:
            aot, elf = DIGESTS[lo]
            if sha(block(source, lo, hi).encode()) != aot or sha(image.read(lo, hi-lo)) != elf:
                raise ValueError(f'room geometry source drift at {lo:08X}')


def replace(source, old, new):
    if source.count(old) != 1:
        raise ValueError(f'room geometry source mismatch at {old[:80]!r}')
    return source.replace(old, new)


def insert(source, pc, line):
    label = f'L_{pc:08X}:\n'
    return replace(source, label, label + '    ' + line + '\n')


def replace_part(source, lo, hi, begin, end, lines):
    before = block(source, lo, hi)
    start = before.index(begin)
    stop = before.index(end, start)
    return replace(source, before, before[:start] + lines + before[stop:])


def plane(offset):
    return API + 'Plane::' + PLANES[int(offset)]


def rewrite_coordinates(source, lo, hi, registers, operation):
    before = block(source, lo, hi)
    candidates = '|'.join(map(str, registers))
    address = rf'\((c\.r\[(?:{candidates})\]\.w\[0\]) \+ (4|8|12|16|20|24)u\)'
    if operation == 'load':
        pattern = rf'ld32\({address}\)'
        rewritten, count = re.subn(pattern, lambda m: f'{API}word({m[1]}, {plane(m[2])})', before)
    else:
        pattern = rf'st32\({address}, '
        rewritten, count = re.subn(pattern, lambda m: f'{TICK}write_extent({m[1]}, {plane(m[2])}, ', before)
    if count == 0:
        raise ValueError(f'missing room geometry {operation} at {lo:08X}')
    return replace(source, before, rewritten)


def restore(source, pc, end, pairs):
    before = block(source, pc, end)
    cursor = before.index('    set32(c.r[15], ld32((c.r[16].w[0] + 164u)));')
    return replace(source, before, f'L_{pc:08X}:\n' +
                   ''.join(f'    {TICK}restore_extent(c.r[{obj}].w[0], c.r[29].w[0] + {stack}u);\n'
                           for obj, stack in pairs) + before[cursor:])


def instrument_unit(source, unit):
    for lo, hi, registers in READS[unit]:
        source = rewrite_coordinates(source, lo, hi, registers, 'load')

    if unit == 'unit_002E.cpp':
        source = replace_part(source, 0x1B8F18, 0x1B907C, '    c.f[0] = ld32((c.r[5].w[0] + 4u));',
                              '    set32(c.r[15], 0u - 1u);',
                              f'    {API}construct(c.r[16].w[0], c.r[17].w[0], c.fcr31);\n'
                              '    c.budget -= 36;\n'
                              '    goto L_001B9014;\n'
                              'L_001B8F8C:\nL_001B8FD0:\nL_001B9014:\n')
        source = rewrite_coordinates(source, 0x1BA518, 0x1BA734, (4, 18), 'store')
        source = rewrite_coordinates(source, 0x1BA858, 0x1BAC24, (2, 18, 19), 'store')
        source = insert(source, 0x1BA734, f'{INDEX}.changed(c.r[18].w[0]);')
        source = insert(source, 0x1BAC20, f'{INDEX}.changed(c.r[18].w[0]);\n'
                        f'    {INDEX}.changed(c.r[19].w[0]);')
        source = replace_part(source, 0x1BAED8, 0x1BAFEC, '    c.f[3] = ld32((c.r[16].w[0] + 64u));',
                              '    c.r[15].d[0] = ld64((c.r[16].w[0] + 176u));\n',
                              f'    {TICK}apply_motion(c, c.r[16].w[0]);\n')
    elif unit == 'unit_002F.cpp':
        source = replace_part(source, 0x1BD878, 0x1BD8DC, '    c.f[0] = ld32((c.r[16].w[0] + 4u));',
                              '    c.r[16].d[0] = ld64((c.r[29].w[0]));',
                              f'    {TICK}translate_extent(c, c.r[16].w[0], c.f[20], c.f[21], c.f[22]);\n')
    elif unit == 'unit_0030.cpp':
        source = replace_part(source, 0x1C3710, 0x1C3798, '    c.r[9].d[0] = ld64((c.r[15].w[0]));',
                              '    c.r[4].d[0] = c.r[16].d[0] + 0ull;\n',
                              f'    if ({API}snapshot_before_service(c, c.r[16].w[0], 68u, 171, 0x001C3710u)) return;\n')
        source = restore(source, 0x1C3DEC, 0x1C3E4C, ((16, 68),))
    elif unit == 'unit_0031.cpp':
        source = replace_part(source, 0x1C4010, 0x1C41F0, '    c.r[9].d[0] = ld64((c.r[15].w[0]));',
                              '    c.f[0] = ld32((c.r[18].w[0] + 96u));',
                              f'    if ({API}snapshot_before_service(c, c.r[16].w[0], 84u, 186, 0x001C4010u)) return;\n'
                              '    set32(c.r[15], c.r[17].w[0]);\n'
                              'L_001C4098:\n'
                              f'    if ({API}snapshot_before_service(c, c.r[17].w[0], 708u, 171, 0x001C4098u)) return;\n')
        source = restore(source, 0x1C48B4, 0x1C4944, ((16, 84), (17, 708)))
    return '#include "at1_room_tick_source.hpp"\n' + source
