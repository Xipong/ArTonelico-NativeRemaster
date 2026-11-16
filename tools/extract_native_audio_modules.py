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

MAGIC = b'AT1PAK01'
HEADER = struct.Struct('<8sIIIIQQQQ32s40s')
ENTRY = struct.Struct('<QII')
SECTOR = 2048
BLOCK = 65536
MAX_LOGICAL = 16 << 30
ISO_BYTES = 3783163904
ISO_SHA256 = 'e35baa27f64b60f05e9abb532b89fce19aedc1a3466c0d5329c77359bcc8cb0e'
ELF_SHA256 = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'


def read_exact(f, n: int) -> bytes:
    data = f.read(n)
    if len(data) != n:
        raise ValueError('truncated game data')
    return data


class PakReader:
    """Independent bounded Python validator/roundtrip decoder, not runtime code."""
    def __init__(self, path: Path):
        self.file = path.open('rb')
        try:
            self.physical_bytes = os.fstat(self.file.fileno()).st_size
            self.header = read_exact(self.file, HEADER.size)
            magic, version, width, sector, block, logical, count, index, data, source, reserved = HEADER.unpack(self.header)
            if (magic, version, width, sector, block, index, reserved) != (MAGIC, 1, 128, SECTOR, BLOCK, 128, bytes(40)):
                raise ValueError('unsupported AT1PAK header/version/geometry/reserved fields')
            if not 0 < logical <= MAX_LOGICAL or logical % SECTOR or count != (logical + BLOCK - 1) // BLOCK:
                raise ValueError('invalid logical size/block count')
            if data != 128 + count * ENTRY.size or data > self.physical_bytes:
                raise ValueError('invalid index/data offset')
            self.index_bytes = read_exact(self.file, count * ENTRY.size)
            self.entries = list(ENTRY.iter_unpack(self.index_bytes))
            self.logical_bytes, self.source_sha256 = logical, source.hex()
            end = data
            for i, (at, size, crc) in enumerate(self.entries):
                want = min(BLOCK, logical - i * BLOCK)
                if not size:
                    if at or crc:
                        raise ValueError('noncanonical zero block')
                elif size != want or at != end or at > self.physical_bytes or size > self.physical_bytes - at:
                    raise ValueError('invalid/truncated/overlapping block extent')
                else:
                    end += size
            if end != self.physical_bytes:
                raise ValueError('unindexed/trailing payload bytes')
        except BaseException:
            self.file.close()
            raise

    def close(self):
        self.file.close()

    def block(self, i: int) -> bytes:
        at, size, crc = self.entries[i]
        if not size:
            return bytes(min(BLOCK, self.logical_bytes - i * BLOCK))
        self.file.seek(at)
        data = read_exact(self.file, size)
        if zlib.crc32(data) != crc:
            raise ValueError('block CRC mismatch')
        return data

    def read(self, offset: int, size: int) -> bytes:
        if offset < 0 or size < 0 or offset > self.logical_bytes or size > self.logical_bytes - offset:
            raise ValueError('read outside logical disc')
        result = bytearray()
        while size:
            i, within = divmod(offset, BLOCK)
            n = min(size, BLOCK - within)
            result += self.block(i)[within:within + n]
            offset += n
            size -= n
        return bytes(result)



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
