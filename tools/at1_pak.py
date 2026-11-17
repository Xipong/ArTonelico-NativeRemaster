"""AT1PAK01 tooling boundary, shared by import and bounded extraction.

Only container geometry, sparse blocks and accessed CRCs are validated here.
The stored source digest is provenance, not authentication. Callers own source
identity, ISO filesystem, archive and publication policy. No game assets.
"""
from __future__ import annotations
import hashlib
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

    def hashes(self) -> tuple[str, str]:
        physical = hashlib.sha256(self.header + self.index_bytes)
        logical = hashlib.sha256()
        for i, (_, size, _) in enumerate(self.entries):
            data = self.block(i)
            logical.update(data)
            if size:
                physical.update(data)
        return physical.hexdigest(), logical.hexdigest()


