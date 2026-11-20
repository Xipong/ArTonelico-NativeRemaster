#!/usr/bin/env python3
"""Identify the first Nemo arrival witness from read-only Japanese retail components.

This checks source assets, not a gameplay run. Nothing is extracted to disk.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct

from artonelico_resources import FormatError, parse_evd, read_elf_index

ELF_SHA256 = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
EVENT_SHA256 = '57146e9ced95710d41b36d3aa770d7106d6b18a915167710e2a422a93cdfba16'
EVENT = 'Event/44.evd'
VA_DELTA = 0xff000  # exact ELF's file-backed PT_LOAD mapping


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def inspect(components):
    elf = (components / 'boot.elf').read_bytes()
    if sha256(elf) != ELF_SHA256:
        raise FormatError('expected the exact Japanese retail boot.elf')
    archive = components / 'assets' / 'RPK.BIN'
    entry, = (e for e in read_elf_index(elf, archive.stat().st_size) if e.name == EVENT)
    with archive.open('rb') as f:
        f.seek(entry.offset)
        raw = f.read(entry.size)
    if len(raw) != entry.size or sha256(raw) != EVENT_SHA256:
        raise FormatError(f'{EVENT} bytes do not match Japanese retail')
    event = parse_evd(raw)
    line = event.records[0]
    opcode, selector = struct.unpack_from('<II', event.command_blocks[0], 6 * 4)
    if line.key != 'dialogue/0' or (opcode, selector) != (0x7ffff0ea, 25):
        raise FormatError('expected first arrival dialogue and its town selector')

    # Event VM 0x191538 selects the handler from 0xa0a32c. Handler 0x194a50
    # calls 0x2d3118 with the next word (a0). For selector >=24 that call
    # stores selector-24 in the town object (+2692). Group 1 names Nemo.
    dispatcher = struct.unpack_from('<I', elf, 0xa0a32c - VA_DELTA + (opcode - 0x7ffff000) * 4)[0]
    call = struct.unpack_from('<I', elf, dispatcher + 8 - VA_DELTA)[0]
    if dispatcher != 0x194a50 or call >> 26 != 3 or (call & 0x03ffffff) << 2 != 0x2d3118:
        raise FormatError('town setup dispatch does not match Japanese retail')
    group = selector - 24
    label_va, = struct.unpack_from('<I', elf, 0x895420 - VA_DELTA + group * 8)
    label_offset = label_va - VA_DELTA
    label = elf[label_offset:elf.index(b'\0', label_offset)].decode('cp932')
    return {
        'scope': 'offline asset identity; not a live arrival',
        'elf_sha256': ELF_SHA256,
        'event': EVENT,
        'event_sha256': EVENT_SHA256,
        'event_size': entry.size,
        'rpk_sector': entry.sector,
        'rpk_offset': f'{entry.offset:#x}',
        'arrival_dialogue': {
            'id': f'{EVENT}:{line.key}', 'text_offset': line.text_offset,
            'source_sha256_nul_inclusive': sha256(line.raw), 'source_text': line.text,
        },
        'town': {'opcode': f'{opcode:#x}', 'handler': f'{dispatcher:#x}',
                 'setup': '0x2d3118', 'selector': selector, 'group': group,
                 'label_va': f'{label_va:#x}', 'label': label},
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('components', type=Path, help='directory containing boot.elf and assets/RPK.BIN')
    args = parser.parse_args()
    try:
        evidence = inspect(args.components)
    except (OSError, ValueError) as error:
        parser.error(str(error))
    print(json.dumps(evidence, ensure_ascii=False, indent=2))


if __name__ == '__main__':
    main()
