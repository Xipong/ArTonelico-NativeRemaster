"""Bind the native target plan to battle allocation, action planning and effects."""

import re
import struct

from aot_stage import source_block as block, sha, replace_once

OWNER = 'ps2::at1_battle_targets::'
SOURCE = '#include "at1_battle_targets_source.hpp"\n'

SPANS = {
    'unit_0033.cpp': (
        (0x1cde10, 0x1cde2c, 'ae47e3d9b962a4d33144ced9c1e8aec889c9e40ae865ea1a96c1af8c1f72c9b9', '60b2f2b22c52eee226c3b6eb2b24886fc8b3ae35ab0157d499dee6285449cd06'),
        (0x1ce6b4, 0x1ce6bc, 'b5425dc3ab9c6d01bec12d87c043dde2776958a3099c489e6c84d08dad825882', '4683089b4707a195018d23453419dbdf5218c98003ecea524d8a8ad7c4023cb7'),
    ),
    'unit_0034.cpp': (
        (0x1d1354, 0x1d1374, '6908f4442e9d882d36140d794ab12c04d6d438eebf18c210f3b72342a8dd8f36', '50742f2ce316313c453526f2963d24a38a4c286cedb15b15d53301d76c249951'),
    ),
    'unit_0037.cpp': (
        (0x1dfe24, 0x1dfe44, '09406ad5d4dee8272644a3d150da7a224dd06c459d2cefdfc76185f5d63fbae7', '246242c6f3057bcebe8cb557fbcc7798cca6f5895ed568efca69a40c17d921eb'),
    ),
    'unit_0038.cpp': (
        (0x1e1a54, 0x1e2228, '9bafef4b9359186749596b4ef9541633e76fbd5548164a91955db0feb632194a', '9d015549ef56f8ff72a0794f8220cfe5f54e4951ff97d532f2830d57cf9c0d7e'),
        (0x1e2270, 0x1e2448, '22918834763371a28c85bd3ebb6c680e71eb91b5c02ff9240888a635265fd3ab', '60dd2d6adfec1c69f24b8f656bdce9307815aa4b3fd1dc07a3c4639b7189a9be'),
        (0x1e2448, 0x1e2704, 'aa4f794fe0c0b40507125de18d2a3174f3e256027d1f835a89704f6fd5f4fcee', '9c8378a72a30d26eb9fb437899e4239d6a963009e206ab34899341afd5f671c4'),
        (0x1e2784, 0x1e27d0, '12f8b2f535f78a8bb0ee3c572c16731f8acac03bd515cb3ba914b6443f30eac7', 'a7115448da7f42f66944a35e8528ba0e8f54bc42d132d88b52dad43594172ecc'),
        (0x1e2804, 0x1e285c, '84d4948d5a2ec1d3b00d9ae9a7b8975d96299b97a8a9a79fc734cba3327bc4f0', '2e7902ee18bce61e5e3e8e8490da6d37f0d1893256e9c9ecf08eba922eebcc55'),
        (0x1e2890, 0x1e28dc, '68b6f0c4a229223756462d9b0e0f18e90421bda861bee8fcbaa99ba1dbf5d259', 'f8e235b189890daa7fd75e207164ff5ddad6edd488242ee97f12616182466570'),
        (0x1e2914, 0x1e2970, '7501abfe4ccc3c9a9d756b5c9771a62a0d4fa79d11e66c98669823b3980e25f5', '4dbed2acaf45de2e308fb77ceff32e46f4e647d40ffb6023b900125a4d372f8e'),
    ),
    'unit_007D.cpp': (
        (0x2f5ff0, 0x2f6018, '871a6ea19de6902416c7b7b5722754b408fa5c6c35b82824b476f781338a4f1e', 'bf0a7a59b2eb4353f33d016edf8a49f18e903c56048c9c719052b7619dc6fd7f'),
        (0x2f6528, 0x2f6540, '9c3f7b550a27b6900659a388599bd2a857fadb33003207cf534ef101938b43b7', '98dd632c54568061848a817e158dccff69395be7364d70bb08ab2aee56e04cc5'),
    ),
    'unit_0080.cpp': (
        (0x30155c, 0x301578, '117347d17548cedc4ba25a7a24ec99c0f8a0de1c071264b18a726c5dd55d894c', 'a3cda2a15253a01f1755e8c297b1d6cd24d2334ed91b7f9fda109ace46f43a11'),
    ),
    'unit_0081.cpp': (
        (0x305304, 0x305324, 'cd282a78c0567ff9051cccfbf9014a220ba00d3275fa7ccad97979cebd8671d7', 'fd6456f2ad9af1683d6e4a51a92ed546a82339f3c68e8e13875d2d7a3a8b8ad4'),
    ),
}

TABLES = {
    0xa23f00: (0x1e1bac, 0x1e1bdc, 0x1e1bfc, 0x1e1c0c, 0x1e1c20, 0x1e1c44,
              0x1e1c68, 0x1e1c78, 0x1e1c8c, 0x1e1cac, 0x1e1cc0),
    0xa23f2c: (0x1e25dc, 0x1e25e4, 0x1e25ec, 0x1e25f4, 0x1e25fc, 0x1e2604,
              0x1e260c, 0x1e2614, 0x1e261c, 0x1e2624),
    0xa23f54: (0x1e2658, 0x1e2670, 0x1e2658, 0x1e2670, 0x1e2684,
              0x1e2684, 0x1e2684, 0x1e2684, 0x1e2684, 0x1e2670),
}


def replace_body(source, lo, hi, new):
    old = block(source, lo, hi)
    old_labels = set(re.findall(r'^L_[0-9A-F]{8}(?=:)', old, re.M))
    live_labels = set(re.findall(r'^L_[0-9A-F]{8}(?=:)', new, re.M))
    source = replace_once(source, old, new)
    for retired in old_labels-live_labels:
        source = re.sub(rf'^    case \d+u: goto {retired};\n', '', source, flags=re.M)
        if re.search(rf'\bgoto {retired};', source):
            raise ValueError(f'battle continuation remains reachable at {retired}')
    return source


def verify(files, image):
    for unit, spans in SPANS.items():
        src = files[unit].decode()
        for lo, hi, aot, elf in spans:
            if sha(image.read(lo, hi - lo)) != elf:
                raise ValueError(f'battle target source drift at {lo:#x}')
    for address, table in TABLES.items():
        if image.read(address, 4*len(table)) != struct.pack(f'<{len(table)}I', *table):
            raise ValueError(f'battle target table drift at {address:#x}')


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
