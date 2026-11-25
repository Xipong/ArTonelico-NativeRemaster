#!/usr/bin/env python3
"""Source-bound Save/Load decoded artwork stage for the Japanese retail AOT."""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import shutil
import struct

from instrument_fastboot_units import ELF_SHA256, ELF_SIZE, plain_path, read_inputs, sha
import instrument_menu_keyboard_units as menu

UNIT = 'unit_000D.cpp'
RECEIPT = 'at1-save-backgrounds-instrumentation.json'
HEADER = 'native/at1_save_phase_art.hpp'
INCLUDE = b'#include "at1_save_phase_art.hpp"\n'
SELECTOR_SPAN = (0x00134040, 0x0013427C)
SPAN_SHA = '1ec137124ba2a58475af43febc03308ab3408a71696a9bed6ef18975e5ffbbff'
SITE = 0x00134248
CALLS = ((0x309798, 0x133cc8), (0x30bf94, 0x133cc8), (0x30bfc4, 0x134c34),
         (0x134c8c, 0x134b6c), (0x134b90, 0x134040), (SITE, 0x134304))
FILES = (b'res/IPU/SAVE_BG1.ipu\0', b'res/IPU/SAVE_BG2.ipu\0', b'res/IPU/SAVE_BG3.ipu\0')


def authenticate_elf(elf):
    elf = plain_path(elf)
    if not elf.is_file() or elf.stat().st_size != ELF_SIZE:
        raise ValueError('Save Backgrounds requires exact SLPS-25604 retail ELF size')
    data = elf.read_bytes()
    if len(data) != ELF_SIZE or sha(data) != ELF_SHA256:
        raise ValueError('Save Backgrounds requires exact SLPS-25604 retail ELF SHA-256')
    phoff = struct.unpack_from('<I', data, 28)[0]
    if phoff > len(data)-32 or struct.unpack_from('<8I', data, phoff) != (
            1, 0x1000, 0x100000, 0x100000, 9938616, 12745834, 7, 4096):
        raise ValueError('Save Backgrounds PT_LOAD drift')

    def word(pc):
        return struct.unpack_from('<I', data, pc-0xff000)[0]

    for pc, target in CALLS:
        if word(pc) != (0x0c000000 | target >> 2):
            raise ValueError(f'Save Backgrounds ELF callsite drift: {pc:08x}')
    if word(0x13424c) != 0x02e0202d:
        raise ValueError('Save Backgrounds decoded buffer delay slot drift')
    for i, name in enumerate(FILES, 6):
        pos = word(0x58e060+8*i)-0xff000
        if not 0 <= pos <= len(data)-len(name) or data[pos:pos+len(name)] != name:
            raise ValueError(f'Save Backgrounds original selector drift: {i}')
    return {'sha256': ELF_SHA256, 'size': ELF_SIZE,
            'decode_seam': f'{SITE:08x}', 'owners': [n[:-1].decode() for n in FILES]}


def bind_unit(raw):
    start, end = (f'L_{pc:08X}:\n'.encode() for pc in SELECTOR_SPAN)
    site = f'L_{SITE:08X}:\n'.encode()
    statement = b'    ps2::at1_save_phase_art::before_pack(c);\n'
    if any(raw.count(k) != 1 for k in (start, end, site, b'#include "units.hpp"\n')) or INCLUDE in raw or statement in raw:
        raise ValueError('Save Backgrounds reapplication or wrong AOT unit')
    lo, hi = raw.index(start), raw.index(end)
    if not lo < raw.index(site) < hi or sha(raw[lo:hi]) != SPAN_SHA:
        raise ValueError('Save Backgrounds complete AOT decode owner drift')
    # Keep the existing resume/call/delay slot unchanged. Inverting this edit
    # recovers the exact complete menu-keyboard output, not just the anchor.
    changed = INCLUDE + raw.replace(site, site+statement, 1)
    if changed.removeprefix(INCLUDE).replace(site+statement, site, 1) != raw:
        raise ValueError('Save Backgrounds AOT round-trip drift')
    return changed


def authenticate_predecessor(files):
    # Menu keyboard is the one earlier stage which changes this complete unit.
    # The producer itself authenticates the full retail unit before editing it.
    try:
        prior = json.loads(files[menu.RECEIPT])
        valid = (prior['format'] == 'at1-menu-keyboard-v1' and
                 prior['elf_sha256'] == ELF_SHA256 and
                 prior['instrumenter_sha256'] == sha(Path(menu.__file__).read_bytes()) and
                 prior['input'][UNIT] == menu.UNIT_SHA256[UNIT] and
                 prior['output'][UNIT] == sha(files[UNIT]))
    except (KeyError, TypeError, ValueError):
        raise ValueError('Save Backgrounds missing or invalid menu-keyboard predecessor receipt') from None
    if not valid:
        raise ValueError('Save Backgrounds complete menu-keyboard predecessor identity drift')
    return {'receipt': sha(files[menu.RECEIPT]), 'unit': prior['output'][UNIT]}


def instrument(folder, output, elf):
    folder, output = plain_path(folder), plain_path(output)
    if output.exists() or output.resolve().is_relative_to(folder.resolve()) or folder.resolve().is_relative_to(output.resolve()):
        raise ValueError('Save Backgrounds requires fresh non-overlapping output')
    source = authenticate_elf(elf)
    files = read_inputs(folder)
    if RECEIPT in files or UNIT not in files:
        raise ValueError('Save Backgrounds stage already applied or target unit missing')
    previous = authenticate_predecessor(files)
    result = {**files, UNIT: bind_unit(files[UNIT])}
    project = Path(__file__).resolve().parents[1]
    receipt = {'format': 'at1-save-backgrounds-instrumentation-v1', 'elf': source,
               'input': {name: sha(data) for name, data in files.items()},
               'output': {name: sha(data) for name, data in result.items()},
               'predecessor': previous, 'owned_span_sha256': SPAN_SHA,
               'instrumenter_sha256': sha(Path(__file__).read_bytes()),
               'module_sources': {HEADER: sha(plain_path(project/HEADER).read_bytes())},
               'hooks': {f'{SITE:08x}': UNIT}}
    if files != read_inputs(folder):
        raise ValueError('Save Backgrounds generated input changed during copy')
    output.mkdir(parents=True)
    try:
        for name, data in result.items():
            with (output/name).open('xb') as f:
                f.write(data)
        with (output/RECEIPT).open('x', encoding='utf-8') as f:
            json.dump(receipt, f, indent=2)
            f.write('\n')
    except BaseException:
        shutil.rmtree(output)
        raise
    return receipt


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('input', 'output', 'elf'):
        parser.add_argument('--'+name, required=True, type=Path)
    args = parser.parse_args()
    receipt = instrument(args.input, args.output, args.elf)
    print('Save Backgrounds', receipt['hooks'], receipt['output'][UNIT])


if __name__ == '__main__':
    main()
