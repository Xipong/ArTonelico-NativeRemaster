#!/usr/bin/env python3
"""Offline witness: selected original movie records, descriptor instructions and MPEG headers."""
import argparse
from collections import Counter
from fractions import Fraction
import hashlib
import json
from pathlib import Path
import struct

from game_source_bindings import ElfImage

ELF_SHA = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
ELF_SIZE = 9974324
TABLE = 0x5922A0
TABLE_RECORDS = 104  # The pinned retail table immediately precedes the live selector.
BEGIN, END = 0x14D230, 0x14D3D0
MOVIES = (35, 41, 42, 72, *range(85, 99), 100, 101)
CALLS = {
    0x14C9FC: 0x14CB88, 0x14CA58: 0x14CFE4, 0x14D02C: 0x14CE04,
    0x14CEA8: 0x36AE40, 0x14CEB8: 0x14D5D8,
    0x14D5F0: 0x14D3D0, 0x14D4A8: 0x182CE8, 0x14D4E4: 0x14D078,
    0x14D514: 0x1351AC, 0x14D540: BEGIN, 0x14D54C: 0x111844,
    0x14D554: 0x10694C,
    0x1987A8: 0x14CA98, 0x198820: 0x14CE04,  # separate VM movie owner
}
WORDS = {
    0x14CA1C: 0x80860007,  # record byte +7: alternate 33-height decode / alpha preparation
    0x14D440: 0x8CEF00D0, 0x14D454: 0x000FA843,  # alternate upload height /2
    0x14D490: 0xAFC00004, 0x14D494: 0x240F0040,  # texture allocation CT32, width=64
    0x14D498: 0xAFCF0008,
    0x14D4A0: 0x240F0006, 0x14D4DC: 0x97C70014,  # material 6, same allocated base each upload
    0x14D4C4: 0x00042180, 0x14D574: 0x02322018,  # source column displacement i*h*64
    0x14D568: 0x000F7903, 0x14D570: 0x55E0FFD4,  # width/16 strip loop
    0x14D138: 0x24050050, 0x14D158: 0x24050052,  # BITBLTBUF, TRXREG
    0x14D150: 0x02128025,  # pack width=16, actual transfer height
    0x198798: 0x3C1300D1, 0x19879C: 0x267086D8, 0x1987A4: 0x26040008,
    0x1987AC: 0x0240282D, 0x1987B8: 0xA6120004, 0x1987BC: 0x240F0001, 0x1987C0: 0xA26F86D8,
    0x19881C: 0x3C0400D1, 0x198824: 0x248486E0, 0x198838: 0xA1E086D8,
}


def need(condition, message):
    if not condition:
        raise ValueError(message)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def descriptor(elf, index, height, sx, sy, offset=(0, 0), rgba=(128,) * 4):
    """Execute only the original leaf's exact small rational cases, not general EE FP."""
    g, f = [0] * 32, [Fraction(0)] * 32
    obj, out = 0x100, 0x400
    g[4:8] = [out, index, height, obj]
    inputs = dict(zip(range(obj + 388, obj + 420, 4), (*rgba, *offset, sx, sy)))
    outputs = {}
    pc, delay, cmp = BEGIN, None, False
    steps = 0
    while pc != END:
        need(BEGIN <= pc < END and steps < 104, 'descriptor escaped its leaf')
        steps += 1
        word = elf.u32(pc)
        op, rs, rt, rd = word >> 26, (word >> 21) & 31, (word >> 16) & 31, (word >> 11) & 31
        fn, shift, imm = word & 63, (word >> 6) & 31, word & 65535
        simm = imm - 65536 if imm >= 32768 else imm
        next_pc, delay = delay if delay is not None else pc + 4, None
        if op == 0 and fn == 0:
            g[rd] = g[rt] << shift
        elif op == 0 and fn == 0x21:
            g[rd] = g[rs] + g[rt]
        elif word == 0x03E00008 and pc == END - 8:  # jr ra; final store is its delay slot
            delay = END
        elif op == 9:
            g[rt] = g[rs] + simm
        elif op == 15:
            g[rt] = imm << 16
        elif op == 0x23 and g[rs] + simm in inputs:
            g[rt] = inputs[g[rs] + simm]
        elif op == 0x2B and (g[rs] + simm - out) in range(0, 84, 4):
            outputs[g[rs] + simm - out] = g[rt]
        elif op == 0x31:
            address = g[rs] + simm
            need(address in inputs or address in (0xA77A74, 0xA77A78, 0xA77A7C), 'unexpected FPU input')
            f[rt] = Fraction(inputs[address]) if address in inputs else Fraction(struct.unpack('<f', elf.read(address, 4))[0])
        elif op == 0x11 and rs == 0:
            g[rt] = int(f[rd])
        elif op == 0x11 and rs == 4:
            f[rd] = Fraction(g[rt])
        elif op == 0x11 and rs == 8 and rt == 2:  # bc1fl, annul on no branch
            if not cmp:
                delay = pc + 4 + 4 * simm
            else:
                next_pc = pc + 8
        elif op == 0x11 and rs == 16 and fn == 0x36:
            cmp = f[rd] <= f[rt]
        elif op == 0x11 and rs == 16 and fn in (0, 2, 3, 0x24):
            a = f[rd]
            if fn == 0x24:
                need(a.denominator == 1, 'case requires EE rounding, outside exact witness')
            f[shift] = {0: lambda: a + f[rt], 2: lambda: a * f[rt],
                        3: lambda: a / f[rt], 0x24: lambda: a}[fn]()
        elif op == 0x11 and rs == 20 and fn == 0x20:
            f[shift] = Fraction(f[rd])
        else:
            raise ValueError(f'unselected descriptor instruction at {pc:#x}')
        g[0], pc = 0, next_pc
    need(len(outputs) == 21, 'incomplete descriptor')
    return {'xy16': [[outputs[p] - 16 * 1728, outputs[p + 4] - 16 * 1824] for p in (32, 64)],
            'uv16': [[outputs[p], outputs[p + 4]] for p in (16, 48)],
            'rgba': [outputs[p] for p in range(0, 16, 4)], 'material': outputs[80]}


def sequence(path):
    with path.open('rb') as stream:
        window = stream.read(65536)
    prefix = b'\x00\x00\x01\xb3'
    at = window.find(prefix)
    need(0 <= at <= len(window) - 12, f'no bounded MPEG sequence header in {path.name}')
    size = int.from_bytes(window[at + 4:at + 7], 'big')
    return {'offset': at, 'width': size >> 12, 'height': size & 4095,
            'sha256_first_12_header_bytes': sha(window[at:at + 12])}


def source_catalog(elf, movies):
    """Enumerate exact retail keys and stream headers, without inferring draw ownership."""
    titles, profiles = [], Counter()
    for record in range(TABLE_RECORDS):
        address, options, sx, sy, _ = struct.unpack('<IIffI', elf.read(TABLE + 20 * record, 20))
        key = elf.cstring(address, 64)[:-1].decode('ascii')
        parts = key.split('/')
        need(len(parts) > 1 and parts[0] == 'movie' and key.lower().endswith('.sfd') and
             all(part and part not in ('.', '..') and '\\' not in part and ':' not in part for part in parts),
             f'invalid pinned SFD key at record {record}')
        header = sequence(movies.joinpath(*(part.upper() for part in parts[1:]))) if movies is not None else None
        size = (header['width'], header['height']) if header is not None else None
        profiles[(options, sx, sy, size)] += 1
        titles.append({'record': record, 'name': key, 'option_word': f'{options:#010x}',
                       'scale_xy': [sx, sy], 'mpeg_header': header})
    return {'scope': 'pinned retail table and optional SFD headers; no draw/state admission claim',
            'record_count': len(titles), 'unique_keys': len({row['name'].upper() for row in titles}),
            'profiles': [{'option_word': f'{o:#010x}', 'scale_xy': [sx, sy], 'mpeg_size': size, 'count': n}
                         for (o, sx, sy, size), n in sorted(profiles.items())], 'records': titles}


def inspect(data, movies=None, *, all_records=False):
    need(len(data) == ELF_SIZE and sha(data) == ELF_SHA, 'requires exact SLPS-25604 retail ELF')
    elf = ElfImage(data, 0x02000000)
    for pc, word in WORDS.items():
        need(elf.u32(pc) == word, f'original strip instruction mismatch at {pc:#x}')
    for pc, target in CALLS.items():
        need(elf.u32(pc) == (3 << 26 | target >> 2), f'original strip edge mismatch at {pc:#x}')
    gif_tag = struct.unpack('<Q', elf.read(0x94B530, 8))[0]
    prim = (gif_tag >> 47) & 2047
    need(prim == 0x156 and (gif_tag >> 46) & 1, 'ordinary sprite GIF PRE/PRIM mismatch')
    threshold = struct.unpack('<f', elf.read(0x9910CC, 4))[0]
    rows = []
    for index in MOVIES:
        p, options, sx, sy, _ = struct.unpack('<IIffI', elf.read(TABLE + index * 20, 20))
        name = elf.cstring(p, 64)[:-1].decode('ascii')
        width, height = (320, 224) if sx >= threshold and sy >= threshold else (640, 448)
        row = {'record': index, 'name': name, 'scale': [sx, sy], 'option_word': f'{options:#010x}',
               'alternate_alpha': bool((options >> 24) & 255), 'decoded_size': [width, height],
               'strip_count': width // 16,
               'strips': [descriptor(elf, i, height, sx, sy) for i in range(width // 16)]}
        if movies is not None:
            row['mpeg_header'] = sequence(movies / name[6:].upper())
            need([row['mpeg_header'][key] for key in ('width', 'height')] == [width, height],
                 f'asset and retail descriptor sizes differ: {name}')
        rows.append(row)
    # Anchor a transformed/non-neutral consumer separately from table defaults.
    sample = descriptor(elf, 7, 224, Fraction(1, 2), 2, (-9, 17), (1, 2, 3, 64))
    report = {'elf_sha256': ELF_SHA, 'descriptor_span_sha256': sha(elf.read(BEGIN, END - BEGIN)),
              'strip_loop_span_sha256': sha(elf.read(0x14D3D0, 0x14D5D8 - 0x14D3D0)),
              'gif_prim': f'{prim:#x}', 'movies': rows, 'shifted_non_neutral_control': sample}
    if all_records:
        report['source_catalog'] = source_catalog(elf, movies)
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--elf', type=Path, required=True)
    parser.add_argument('--movies', type=Path, help='optional retail component movies directory')
    parser.add_argument('--all-records', action='store_true', help='enumerate all retail SFD keys and option/extent profiles')
    args = parser.parse_args()
    try:
        need(args.elf.stat().st_size == ELF_SIZE, 'retail ELF size mismatch')
        print(json.dumps(inspect(args.elf.read_bytes(), args.movies, all_records=args.all_records), indent=2))
    except (OSError, ValueError) as error:
        parser.exit(2, str(error) + '\n')


if __name__ == '__main__':
    main()
