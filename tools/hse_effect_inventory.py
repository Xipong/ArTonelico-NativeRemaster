#!/usr/bin/env python3
"""Inventory all retail HSE effect modes from their three source dispatch tables.

The input is the pinned JP ELF and *raw* AOT, not a capture or transformed
PLAYER. This is a source inventory, never a renderer admission receipt. It
does not publish retail bytes and cannot grant permission to skip a writer.
"""
from __future__ import annotations

import argparse
from hashlib import sha256
import json
from pathlib import Path
import re
from struct import unpack

from instrument_effect_asset_units import body
from instrument_effect_source_units import ELF_SHA256, UNIT_PINS, authenticate_elf
from resource_profile import load_profile, validate_elf


# The table address and count are decoded from the authenticated instructions
# at each guard, rather than copied from a second 38-element Python table.
DISPATCHERS = {
    'initialize': (0x17C830, 0x17CB88, 0x17C86C),
    'update': (0x17DCA4, 0x17E110, 0x17DCEC),
    'render': (0x17F0BC, 0x17F2A4, 0x17F134),
}

# Descriptive families of the verified render case bodies. They are not game
# names: separate modes can animate the same raster algorithm differently.
RENDER_ROUTES = {
    0x17F15C: ('direct-quad', (0x17F188,), None),
    0x17F22C: ('layered-quad', (0x17F22C,), None),
    0x17F23C: ('horizontal-wave', (0x17F244,), 1),
    0x17F1B0: ('vertical-wave', (0x17F244,), 0),
    0x17F1A0: ('vertical-wave-composite', (0x17F1A0,), None),
    0x17F1BC: ('direct-quad-alpha-override', (0x17F20C,), None),
    0x17F21C: ('horizontal-wave-or-layered-quad', (0x17F244, 0x17F22C), 1),
    0x17F26C: ('control-command', (), None),
    0x17F264: ('external-painter', (0x17F264,), None),
    0x17F254: ('offset-surface', (0x17F254,), None),
}

CONTROL_COMMANDS = {
    22: 'clear flags[12]',
    23: 'set flags[12]',
    24: 'set flags[9]',
    25: 'clear flags[9]',
    26: 'clear flags[13]; set flags[11]',
    27: 'clear flags[13] and flags[11]',
    28: 'set flags[13]; clear flags[11]; actor alpha = 128',
    29: 'set flags[14]',
    30: 'clear flags[14]',
    31: 'blend = 1',
    32: 'blend = 3',
}


def hx(value):
    return f'0x{value:08x}'


def decode_table(image, guard):
    """Decode this compiler's bounded sltiu/sll/lui/addiu/addu/lw/jr switch."""
    words = unpack('<10I', image.read(guard, 40))
    compare, branch, _, shift, upper, lower, add, read, jump, delay = words
    if (compare >> 16 != 0x2DCF or branch >> 16 != 0x51E0 or
            shift != 0x000E7880 or upper >> 16 != 0x3C0E or
            lower >> 16 != 0x25CE or add != 0x01EE7821 or
            read != 0x8DEF0000 or jump != 0x01E00008 or delay):
        raise ValueError('HSE switch instruction shape drift at ' + hx(guard))
    count = compare & 0xFFFF
    if not 1 <= count <= 256:
        raise ValueError('HSE switch count out of bounds')
    signed_lower = (lower & 0xFFFF) - (0x10000 if lower & 0x8000 else 0)
    address = (((upper & 0xFFFF) << 16) + signed_lower) & 0xFFFFFFFF
    if address & 3:
        raise ValueError('HSE switch table is not aligned')
    targets = unpack(f'<{count}I', image.read(address, count * 4))
    return address, targets


def source_calls(image, source, lo, hi, units):
    """Cross-check decoded ELF JAL targets with raw AOT slot/callee mappings."""
    calls = {}
    for pc in range(lo, hi, 4):
        word = image.u32(pc)
        if word >> 26 != 3:
            continue
        target = ((pc + 4) & 0xF0000000) | ((word & 0x3FFFFFF) << 2)
        # The translator's return address and depth fallback identify the
        # instruction even when its JAL does not start an AOT basic block.
        pattern = (rf'c\.r\[31\]\.sd\[0\] = static_cast<std::int32_t>\(0x{pc + 8:08X}u\);'
                   rf'[^\n]*?unit_([0-9A-F]{{4}})\(c, (\d+)u, depth \+ 1u\);'
                   rf' else \{{ c\.pc = 0x{target:08X}u; return; \}}')
        matches = list(re.finditer(pattern, source))
        if len(matches) != 1:
            raise ValueError('HSE ELF/AOT call mismatch at ' + hx(pc))
        unit, slot = matches[0].groups()
        name = f'unit_{unit}.cpp'
        if name in units and f'case {slot}u: goto L_{target:08X};' not in units[name]:
            raise ValueError('HSE AOT callee entry drift at ' + hx(target))
        calls[pc] = {'site': hx(pc), 'target': hx(target), 'unit': name, 'slot': int(slot)}
    return calls


def inventory(elf: bytes, generated: Path):
    authenticate_elf(elf)
    image = validate_elf(elf, load_profile())
    units = {}
    for name in ('unit_001E.cpp', 'unit_001F.cpp'):
        data = (generated / name).read_bytes()
        if sha256(data).hexdigest() != UNIT_PINS[name]:
            raise ValueError('HSE inventory requires intact raw AOT: ' + name)
        units[name] = data.decode('ascii')
    source = units['unit_001F.cpp']
    tables, scopes = {}, {}
    for kind, (lo, hi, guard) in DISPATCHERS.items():
        address, targets = decode_table(image, guard)
        for target in targets:
            if not lo <= target < hi or target & 3:
                raise ValueError('HSE switch target escaped ' + kind)
            if source.count(f'\nL_{target:08X}:\n') != 1:
                raise ValueError('HSE AOT switch target missing: ' + hx(target))
            if not re.search(rf'case \d+u: goto L_{target:08X};', source):
                raise ValueError('HSE AOT switch entry missing: ' + hx(target))
        tables[kind] = targets
        scopes[kind] = {
            'entry': hx(lo), 'end': hx(hi), 'guard': hx(guard),
            'table': hx(address), 'count': len(targets),
            'table_sha256': sha256(image.read(address, len(targets) * 4)).hexdigest(),
            'elf_body_sha256': sha256(image.read(lo, hi - lo)).hexdigest(),
            'aot_body_sha256': sha256(body(source, lo, hi).encode('ascii')).hexdigest(),
        }
    if len({len(table) for table in tables.values()}) != 1:
        raise ValueError('HSE lifecycle mode domains disagree')
    calls = source_calls(image, source, 0x17F15C, 0x17F270, units)
    # The hybrid case tests effect+24 with SLTIU 2. This is an unsigned
    # subtype boundary; negative/sign-extended values do not select waves.
    if unpack('<4I', image.read(0x17F21C, 16)) != (0x8E0F0018, 0x2DEF0002, 0x55E00006, 0x0200202D):
        raise ValueError('HSE hybrid subtype branch drift')
    rows = []
    for mode, target in enumerate(tables['render']):
        if target not in RENDER_ROUTES:
            raise ValueError('unclassified HSE render entry: ' + hx(target))
        family, sites, argument = RENDER_ROUTES[target]
        row = {'mode': mode, 'kind': 'control' if mode in CONTROL_COMMANDS else 'effect',
               'initialize_entry': hx(tables['initialize'][mode]),
               'update_entry': hx(tables['update'][mode]), 'render_entry': hx(target),
               'family': family, 'render_calls': [calls[site] for site in sites]}
        if argument is not None:
            row['wave_axis_argument'] = argument
        if mode == 10:
            row['wave_condition'] = 'uint32(effect+24) < 2'
        if mode in CONTROL_COMMANDS:
            row['command'] = CONTROL_COMMANDS[mode]
            row['restores_previous_mode'] = True
        rows.append(row)
    return {'format': 'at1-hse-effect-inventory-v1', 'elf_sha256': ELF_SHA256,
            'raw_aot_sha256': {name: UNIT_PINS[name] for name in units},
            'dispatchers': scopes, 'modes': rows,
            'note': 'Source reachability only; no runtime frequency, campaign coverage, or render admission claim.'}


def markdown(result):
    lines = ['| Mode | Init entry | Update entry | Render entry | Render family |',
             '| --- | --- | --- | --- | --- |']
    for row in result['modes']:
        lines.append('| ' + ' | '.join(str(row[name]) for name in
                     ('mode', 'initialize_entry', 'update_entry', 'render_entry', 'family')) + ' |')
    return '\n'.join(lines) + '\n'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--elf', type=Path, required=True)
    parser.add_argument('--generated', type=Path, required=True, help='unmodified generated-raw directory')
    parser.add_argument('--format', choices=('json', 'markdown'), default='json')
    args = parser.parse_args()
    result = inventory(args.elf.read_bytes(), args.generated)
    print(markdown(result) if args.format == 'markdown' else json.dumps(result, indent=2), end='\n')


if __name__ == '__main__':
    main()
