"""Bind native game cadence to the original frame, scanline and wait owners."""

from functools import lru_cache
from hashlib import sha256
import re
from struct import iter_unpack

from resource_profile import load_profile, validate_elf

SPANS = {
    'unit_0001.cpp': (
        (0x106778, 0x1067a0, '535c3a69aab945b125fa9aa1a28ad8f2e79d4a3e3feb635547d97399b662e5a7', 'scan_start', ()),
        (0x10681c, 0x10682c, '36a9068de508eff02f881e858cbd1fd601c1830fa0918a6e7aef7feb6f5e77ba', 'quota', (0x10681c,)),
        (0x106a0c, 0x106b6c, '6017f52b078e58d6c1575b24e443a9e2d339288d1f684f440deba3b8b0c5c056', 'finish',
         (0x106b50, 0x106a98, 0x106aa8, 0x106adc, 0x106ae4, 0x106b3c)),
        (0x106b6c, 0x106c68, 'edf653a848604524f243f94e03ea5d2164326642f9acee95dce7af75d837aecb', 'finish', (0x106b6c,)),
    ),
    'unit_000E.cpp': (
        (0x13a124, 0x13a178, '99f748c0c91ac9498420d1c9f7dafafd7e010e68f610e6ae00ce7140fda7fd34', 'campaign',
         (0x13a124, 0x13a12c, 0x13a150, 0x13a170)),
    ),
    'unit_0013.cpp': (
        (0x14eea0, 0x14eebc, 'e3bd7f9ac513ab20b237daa9f4b2996830f8e11b57a99f869f59b6a6d3c9136e', 'scan_interrupt', ()),
    ),
    'unit_0020.cpp': (
        (0x183dc4, 0x183dd4, '20297c85db2b01ec1ca237b9bb51ea4b3ebe41811ba7338c2b946945e73b8444', 'scan_seed', ()),
    ),
    'unit_008F.cpp': (
        (0x33dc68, 0x33dd00, 'bf23a984d199104bcf84321f9b603598954713cc1d88b0897c6bf4861d753b4e', 'wait', (0x33dc68, 0x33dc94)),
    ),
    'unit_0090.cpp': (
        (0x343450, 0x343480, '386660396d38aeba8d5aaf6404d2f0d041ebd14544375b2ca6a5ce11256b7406', 'retired', ()),
        (0x343570, 0x3436a8, '40200c5a32aaf27927c8d5fcb9dba84d56c4d74fc351fe92c80bb9256ce8103f', 'retired', ()),
    ),
}

# The only calls to these inner waits and SetVSyncFlag are replaced as a group.
CALLERS = {
    0x106a0c: (0x106b58,),
    0x33dc68: (0x101858, 0x1018c8, 0x106770, 0x106c90, 0x10d440, 0x10d4c8, 0x1cd060, 0x1cd0b0),
    0x343450: (0x343610,),
    0x343570: (0x33dc8c,),
    0x343600: (0x33dcc8,),
}


@lru_cache(maxsize=1)
def authenticate(elf):
    validate_elf(elf, load_profile())
    found = {pc: [] for pc in CALLERS}
    addresses = {pc | alias for pc in CALLERS for alias in (0, 0x20000000, 0x30000000, 0x80000000, 0xa0000000)}
    for index, (word,) in enumerate(iter_unpack('<I', elf[:len(elf) // 4 * 4])):
        if word in addresses:
            raise ValueError('frame cadence inner wait has an indirect caller')
        target = (word & 0x3ffffff) * 4
        if word >> 26 in (2, 3) and target in found:
            found[target].append(index * 4 + 0xff000)
    if {pc: tuple(sites) for pc, sites in found.items()} != CALLERS:
        raise ValueError('frame cadence ELF caller set changed')


def part(text, first, last):
    a, b = f'L_{first:08X}:\n', f'L_{last:08X}:\n'
    if text.count(a) != 1 or text.count(b) != 1 or text.index(a) >= text.index(b):
        raise ValueError('frame cadence source boundaries changed')
    return text[text.index(a):text.index(b)]


def instrument_unit(name, text, elf):
    if name not in SPANS:
        return text
    authenticate(elf)
    for first, last, pin, owner, entries in SPANS[name]:
        old = part(text, first, last)
        if sha256(old.encode()).hexdigest() != pin:
            raise ValueError(f'frame cadence AOT changed: {first:#x}')
        if owner == 'scan_start':
            changed = old.replace(
                '    c.r[15].d[0] = c.r[15].d[0] | 16ull;\n'
                '    set32(c.r[14], 0u + 131u);\n'
                '    st32((c.r[15].w[0]), c.r[14].w[0]);\n',
                '    ps2::frame_finish_source::authenticate();\n'
                '    ps2::at1_game_cadence::start_scan();\n',
            )
        elif owner == 'scan_interrupt':
            changed = old.replace(
                '    c.r[15].sd[0] = static_cast<std::int32_t>(0x10000000u);\n'
                '    set32(c.r[15], ld32((c.r[15].w[0])));\n'
                '    st32((c.r[28].w[0] - 17236u), c.r[15].w[0]);\n',
                '    ps2::frame_finish_source::authenticate();\n'
                '    st32(c.r[28].w[0] - 17236u, ps2::at1_game_cadence::scanlines());\n',
            )
        elif owner == 'scan_seed':
            changed = old.replace(
                '    c.r[15].sd[0] = static_cast<std::int32_t>(0x10000000u);\n'
                '    set32(c.r[4], ld32((c.r[15].w[0])));\n',
                '    ps2::frame_finish_source::authenticate();\n'
                '    set32(c.r[4], ps2::at1_game_cadence::scanlines());\n',
            )
        else:
            labels = re.findall(r'^L_([0-9A-F]{8}):$', old, re.M)
            if set(entries) - {int(label, 16) for label in labels}:
                raise ValueError('frame cadence continuation label missing')
            changed = ''
            for label in labels:
                changed += f'L_{label}:\n'
                if int(label, 16) in entries:
                    arguments = f'c, 0x{label}u' if owner != 'quota' else 'c'
                    if owner == 'finish':
                        arguments += ', depth'
                    changed += f'    ps2::at1_game_cadence::{owner}({arguments});\n    return;\n'
                else:
                    changed += '    ps2::frame_finish_source::retired();\n'
        if changed == old:
            raise ValueError('frame cadence producer cut missing')
        text = text.replace(old, changed, 1)
    return '#include "at1_game_cadence.hpp"\n' + text
