#!/usr/bin/env python3
"""Inspect the retail SFD catalog, decoded sizes and installed MPEG stream headers."""
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import struct

from game_source_bindings import ElfImage

ELF_SHA = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
ELF_SIZE = 9974324
TABLE = 0x5922A0
TABLE_RECORDS = 104  # The pinned retail table immediately precedes the live selector.
MOVIES = (35, 41, 42, 72, *range(85, 99), 100, 101)


def need(condition, message):
    if not condition:
        raise ValueError(message)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def sequence(path):
    with path.open('rb') as stream:
        window = stream.read(65536)
    prefix = b'\x00\x00\x01\xb3'
    at = window.find(prefix)
    need(0 <= at <= len(window) - 12, f'no bounded MPEG sequence header in {path.name}')
    size = int.from_bytes(window[at + 4:at + 7], 'big')
    return {'offset': at, 'width': size >> 12, 'height': size & 4095,
            'sha256_first_12_header_bytes': sha(window[at:at + 12])}


def inspect(data, movies=None, *, all_records=False):
    need(len(data) == ELF_SIZE and sha(data) == ELF_SHA, 'requires exact SLPS-25604 retail ELF')
    elf = ElfImage(data, 0x02000000)
    threshold, = struct.unpack('<f', elf.read(0x9910CC, 4))
    titles, selected, profiles = [], [], Counter()
    for record in (range(TABLE_RECORDS) if all_records else MOVIES):
        address, options, sx, sy, _ = struct.unpack('<IIffI', elf.read(TABLE + 20 * record, 20))
        key = elf.cstring(address, 64)[:-1].decode('ascii')
        parts = key.split('/')
        need(len(parts) > 1 and parts[0] == 'movie' and key.lower().endswith('.sfd') and
             all(part and part not in ('.', '..') and '\\' not in part and ':' not in part for part in parts),
             f'invalid pinned SFD key at record {record}')
        header = sequence(movies.joinpath(*(part.upper() for part in parts[1:]))) if movies is not None else None
        row = {'record': record, 'name': key, 'option_word': f'{options:#010x}'}
        size = (header['width'], header['height']) if header else None
        if all_records:
            titles.append(dict(row, scale_xy=[sx, sy], mpeg_header=header))
            profiles[(options, sx, sy, size)] += 1
        if record in MOVIES:
            decoded = (320, 224) if sx >= threshold and sy >= threshold else (640, 448)
            row.update(scale=[sx, sy], alternate_alpha=bool(options >> 24),
                       decoded_size=list(decoded), strip_count=decoded[0] // 16)
            if header:
                need(size == decoded, f'asset and retail descriptor sizes differ: {key}')
                row['mpeg_header'] = header
            selected.append(row)
    report = {'elf_sha256': ELF_SHA, 'movies': selected}
    if all_records:
        report['source_catalog'] = {
            'scope': 'pinned retail table and optional SFD headers; no draw/state admission claim',
            'record_count': len(titles), 'unique_keys': len({row['name'].upper() for row in titles}),
            'profiles': [{'option_word': f'{o:#010x}', 'scale_xy': [sx, sy], 'mpeg_size': size, 'count': count}
                         for (o, sx, sy, size), count in sorted(profiles.items())],
            'records': titles}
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
