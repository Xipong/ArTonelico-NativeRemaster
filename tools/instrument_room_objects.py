"""Bind active room membership to its native owner and skip vacant slots."""

import re

from instrument_scene_units import block, sha


SPANS = {
    'unit_002A.cpp': (
        (0x1AAD4C, 0x1AB564,
         'c00c0fd2b2b7bec28684a6845ee57028eea69d24070c361c31b6d769ec4c958d',
         '269eb91b84a4bc90c199f7f96c5586e8cfb8518bb75f85635bae6f6a2ba11651'),
    ),
    'unit_002B.cpp': (
        (0x1AEDB8, 0x1AEDE0,
         '91a8e209e57bc437e0dad72c9ab813d0f9010a8996cd797ed6760bbc96d13ad2',
         'a5c00bce8797e649185e287664aebea3da949f3a08ce006532f6e47943174cf2'),
    ),
    'unit_002C.cpp': (
        (0x1B0768, 0x1B0BDC,
         'afd406398eccc54ebc4cb32f64b6eb6f7785e6cb60178f14da760b9a7f7d064f',
         'dae6d115562a8bf4a747a834762ea5bfa7fc83c914613ed4bd9bc6bc25d853a5'),
        (0x1B0D34, 0x1B18DC,
         '07f1133354fff2f515867d1232121c9a183bcc25b960ab18ea161a505507c73e',
         'fa5acecdc91a7502504fede4fdbda24944be5fd33e4737bd2b6a83c5dcd5914f'),
        (0x1B19B4, 0x1B1B74,
         '574e5236898d7db34392bff457b21beb313412a495bfa4b971d76cc7abc15e1c',
         'e3223a3452ed0e8e55d5091523565a6ed6ffbfefe8c69846a7e15cdfcdb88da7'),
        (0x1B1D94, 0x1B2420,
         'e43196b3337e3671ff7b956b2923a34159751e2ae0ecf2519d39cbece86ccb52',
         '1a63ce106903672c31cbb38535299429723c48e586d1562fe1636f9139587197'),
        (0x1B2860, 0x1B2A2C,
         '276c9d789ed9fba40aadd4d07bb0a372d0bad5fc747a16ca331648f9e920220b',
         '7b7e87117a6f2cdfae159a5a794693aa9d2c9d3dc7c8373d80a36eb829036233'),
        (0x1B2D50, 0x1B2DF8,
         'd54a58da907dca92646668cce615b40b5fa93a233ed2f0305e140cbab0de2307',
         '4b2811c93d54624aa4f569ef9348a201e8f77baa383b9ebd419cba581e58129d'),
    ),
}
CALLERS = (
    (0x19F7F8, 0x0C06CB6A), (0x1C8390, 0x0C06CB6A), (0x1C85D8, 0x0C06CB6A),
    (0x1B0A3C, 0x0C06C2C1), (0x1B0AE8, 0x0C06C2C1), (0x1B2A18, 0x0C06CA18),
    (0x1A7D58, 0x0C06AB53),
)

# The candidate loop, the source slot register, and the charge for an empty
# iteration. The actual operation on each selected object remains with its
# existing gameplay consumer.
LOOPS = {
    'unit_002A.cpp': ((0x1AAE40, 16, 7),),
    'unit_002C.cpp': (
        (0x1B0860, 12, 7), (0x1B0928, 12, 7), (0x1B09DC, 17, 8), (0x1B0B6C, 17, 8),
        (0x1B0D34, 17, 8), (0x1B0FE0, 16, 7),
        (0x1B1038, 16, 7), (0x1B10A8, 16, 7), (0x1B1140, 16, 7), (0x1B11D8, 16, 7),
        (0x1B1288, 16, 7), (0x1B1364, 16, 7), (0x1B13EC, 16, 7), (0x1B1474, 16, 7),
        (0x1B151C, 16, 7), (0x1B15CC, 16, 7), (0x1B1658, 16, 7), (0x1B19B4, 16, 7), (0x1B1A30, 16, 9),
        (0x1B1AB4, 16, 7), (0x1B1B30, 16, 9), (0x1B1FE8, 12, 7), (0x1B2120, 17, 8),
        (0x1B21C0, 13, 7), (0x1B2234, 16, 7), (0x1B28B8, 18, 7),
    ),
}
INTERACTION_CELLS = ((0x1B1D94, 28), (0x1B1E0C, 0), (0x1B1EA0, 8), (0x1B1F34, 16))
SCRIPT_VOLUME_QUERIES = (
    (0x1B16E0, 'skip_outside_actor_support', 16, 0x1B1704),
    (0x1B1794, 'skip_outside_event_cell', 17, 0x1B1808),
    (0x1B1884, 'skip_outside_translated_room', 16, 0x1B18AC),
)

# Some original branches put the effective address in a saved register before
# a second lookup. Limit the conversion to those specific loads.
ALIASES = (
    (0x1B0894, 0x1B08D0, 14, 2), (0x1B0950, 0x1B098C, 14, 2),
    (0x1B09DC, 0x1B0A10, 16, 2), (0x1B0A64, 0x1B0ABC, 16, 2),
    (0x1B0B6C, 0x1B0BA4, 16, 2), (0x1B0D34, 0x1B0D90, 16, 4),
    (0x1B1794, 0x1B1808, 16, 2), (0x1B1D94, 0x1B1DE0, 17, 1),
    (0x1B1E0C, 0x1B1E58, 17, 1), (0x1B1EA0, 0x1B1EEC, 17, 1),
    (0x1B1F34, 0x1B1F80, 17, 1), (0x1B1FE8, 0x1B20D4, 11, 2),
    (0x1B2120, 0x1B2184, 16, 2),
)
API = 'ps2::at1_room_objects_source::'
BASE_LOOKUP = re.compile(r'ld32\(\((c\.r\[\d+\]\.w\[0\]) \+ 8312u\)\)')


def substitute(source, before, after, count=1):
    if source.count(before) != count:
        raise ValueError(f'active room source mismatch for {before!r}')
    return source.replace(before, after)


def replace_body(source, lo, hi, native=None):
    original = block(source, lo, hi)
    replacement = f'L_{lo:08X}:\n    {API}{native}(c);\n    return;\n' if native else ''
    remainder = source.replace(original, '')
    for label in re.findall(r'^L_[0-9A-F]{8}:', original, re.M):
        if native and label == f'L_{lo:08X}:':
            continue
        if f'goto {label[:-1]};' in remainder:
            replacement += label + '\n'
    return substitute(source, original, replacement +
                      '    throw std::runtime_error("Retired active room object continuation");\n')


def gate_state_lookups(source):
    previous = block(source, 0x1B2860, 0x1B2A08)
    gate_state = substitute(previous, 'ld32((c.r[16].w[0]))', f'{API}slot(c.r[18].w[0])', 2)
    for dst in (15, 14):
        old = (f'    set32(c.r[15], c.r[15].w[0] + c.r[19].w[0]);\n'
               f'    set32(c.r[{dst}], ld32((c.r[15].w[0])));')
        gate_state = substitute(gate_state, old, f'    set32(c.r[{dst}], {API}slot(c.r[18].w[0]));')
    source = substitute(source, previous, gate_state)
    return substitute(source, 'set32(c.r[4], c.r[4].w[0] + 16024u); ', '')


def instrument_unit(source, unit, image):
    for lo, hi, aot_digest, elf_digest in SPANS[unit]:
        if sha(block(source, lo, hi).encode()) != aot_digest or sha(image.read(lo, hi-lo)) != elf_digest:
            raise ValueError(f'active room object source drift at {lo:08X}')
    for pc, word in CALLERS:
        if image.u32(pc) != word:
            raise ValueError(f'active room object caller drift at {pc:08X}')

    if unit == 'unit_002B.cpp':
        original = block(source, 0x1AEDB8, 0x1AEDE0)
        tail = '    c.r[4].sd[0] = static_cast<std::int32_t>(0x00D10000u);\n'
        source = substitute(source, original, f'L_001AEDB8:\n    {API}reset(c);\n' +
                            original[original.index(tail):])

    if unit == 'unit_002C.cpp':
        # None of these standalone spawn and active-gate entries has a caller
        # or an aligned pointer in the bound retail ELF. Room-table gate and
        # allocation functions have live callers and retain their own storage.
        for lo, hi, action in ((0x1B0768, 0x1B0818, None), (0x1B0B04, 0x1B0B40, 'clear'),
                               (0x1B2D50, 0x1B2DA8, None), (0x1B2DA8, 0x1B2DF8, 'publish'),
                               (0x1B23E4, 0x1B2420, 'reverse_lookup')):
            source = replace_body(source, lo, hi, action)
        for lo, hi, register, count in ALIASES:
            original = block(source, lo, hi)
            load = f'ld32((c.r[{register}].w[0] + 8u))'
            source = substitute(source, original, substitute(original, load,
                                f'{API}slot_from_alias(c.r[{register}].w[0])', count))
        source = gate_state_lookups(source)
        for pc, offset in INTERACTION_CELLS:
            label = f'L_{pc:08X}:\n'
            source = substitute(source, label, label +
                                f'    if ({API}skip_outside_cell(c, {offset}u, 0x{pc:08X}u)) return;\n')
        for pc, query, cursor, exit_pc in SCRIPT_VOLUME_QUERIES:
            label = f'L_{pc:08X}:\n'
            source = substitute(source, label, label +
                                f'    if ({API}{query}(c)) return;\n'
                                f'    if (c.r[{cursor}].w[0] == 256u) {{ c.budget += 3; goto L_{exit_pc:08X}; }}\n')

    for pc, cursor, cost in LOOPS.get(unit, ()):
        label = f'L_{pc:08X}:\n'
        source = substitute(source, label, label +
                            f'    if ({API}skip_empty(c, {cursor}u, {cost}u, 0x{pc:08X}u)) return;\n')
    source = BASE_LOOKUP.sub(rf'{API}slot_from_base(\1)', source)
    if ' + 8312u' in source or ' + 16024u' in source:
        raise ValueError(f'unconverted active room storage access in {unit}')
    return '#include "at1_room_objects_source.hpp"\n' + source
