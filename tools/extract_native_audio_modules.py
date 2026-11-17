#!/usr/bin/env python3
"""Extract only the pinned retail audio module pack; never modify game data.

Python standard library only. This does not execute or redistribute game code.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import struct
import zlib

# Load the sibling boundary by path: legacy callers also load this tool using
# spec_from_file_location without adding tools/ to sys.path. Do not alter their
# import search path or accidentally select an unrelated installed at1_pak.
import importlib.util as _import_util
_pak_spec = _import_util.spec_from_file_location(
    '_at1_pak_boundary', Path(__file__).with_name('at1_pak.py'))
_pak = _import_util.module_from_spec(_pak_spec)
_pak_spec.loader.exec_module(_pak)
MAGIC, HEADER, ENTRY = _pak.MAGIC, _pak.HEADER, _pak.ENTRY
SECTOR, BLOCK, MAX_LOGICAL = _pak.SECTOR, _pak.BLOCK, _pak.MAX_LOGICAL
read_exact, PakReader = _pak.read_exact, _pak.PakReader
ISO_BYTES = 3783163904
ISO_SHA256 = 'e35baa27f64b60f05e9abb532b89fce19aedc1a3466c0d5329c77359bcc8cb0e'
ELF_SHA256 = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'


def root_files(reader):
    pvd = reader.read(16 * SECTOR, SECTOR)
    if pvd[:7] != b'\x01CD001\x01':
        raise ValueError('missing ISO9660 PVD')
    lba, size = struct.unpack_from('<I', pvd, 158)[0], struct.unpack_from('<I', pvd, 166)[0]
    if not 34 <= size <= 16 << 20:
        raise ValueError('invalid root directory size')
    directory = reader.read(lba * SECTOR, size)
    files, at = {}, 0
    while at < size:
        n = directory[at]
        if not n:
            at = (at // SECTOR + 1) * SECTOR
            continue
        if n < 34 or at + n > size:
            raise ValueError('invalid directory record')
        row = directory[at:at+n]
        namesize = row[32]
        if 33 + namesize > n or row[25] & 0x80:
            raise ValueError('unsupported directory name/multi-extent')
        name = row[33:33+namesize].split(b';')[0]
        if name not in {b'\0', b'\1'}:
            name = name.decode('ascii').upper()
            if name in files:
                raise ValueError('duplicate member')
            sector, length = struct.unpack_from('<I', row, 2)[0], struct.unpack_from('<I', row, 10)[0]
            if sector * SECTOR > reader.logical_bytes or length > reader.logical_bytes-sector*SECTOR:
                raise ValueError('member outside disc')
            files[name] = (sector * SECTOR, length, bool(row[25] & 2))
        at += n
    return files


def extract(pak_path, elf_path, output):
    # Source identity is tied to the real boot, not just a self-declared header.
    with elf_path.open('rb') as source:
        elf = source.read(9974325)
    if len(elf) != 9974324 or hashlib.sha256(elf).hexdigest() != ELF_SHA256:
        raise ValueError('unsupported boot.elf')
    # Exact root triple from this pinned ELF: pointer / RPK sector / byte size.
    pointer, sector, size = struct.unpack_from('<III', elf, 0x3ed364 - 0xff000)
    if (pointer, sector, size) != (0x909c98, 597831, 182272):
        raise ValueError('modules root binding drift')
    reader = PakReader(pak_path)
    try:
        if reader.logical_bytes != ISO_BYTES or reader.source_sha256 != ISO_SHA256:
            raise ValueError('unsupported disc identity')
        files = root_files(reader)
        start, length, directory = files['SLPS_256.04']
        if directory or length != len(elf) or reader.read(start, length) != elf:
            raise ValueError('disc boot mismatch')
        start, length, directory = files['RPK.BIN']
        relative = sector * SECTOR
        if directory or length != 1366632448 or relative+size > length:
            raise ValueError('unsupported RPK extent')
        data = reader.read(start+relative, size)
        receipt = dict(root_name='fpack/modules.fp',
            rpk_relative_offset=relative, length=size, iso_logical_offset=start+relative,
            sha256=hashlib.sha256(data).hexdigest(), elf_sha256=ELF_SHA256,
            verification='Pinned boot matches disc; index bounds and accessed-block CRC checked; whole disc SHA not recalculated',
            physical_blocks=[dict(block=i,offset=reader.entries[i][0],length=reader.entries[i][1],crc32=reader.entries[i][2])
                for i in range((start+relative)//BLOCK,(start+relative+size-1)//BLOCK+1)])
        with output.open('xb') as f:
            f.write(data)
        print(json.dumps(receipt, indent=2))
    finally:
        reader.close()

if __name__ == '__main__':
    p = argparse.ArgumentParser(description='Read-only bounded modules.fp extraction from your AT1PAK01; never alters game files.')
    p.add_argument('--pak', type=Path, required=True)
    p.add_argument('--elf', type=Path, required=True)
    p.add_argument('--output', type=Path, required=True)
    a = p.parse_args()
    extract(a.pak, a.elf, a.output)

