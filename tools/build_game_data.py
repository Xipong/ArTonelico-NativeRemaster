#!/usr/bin/env python3
"""Import the pinned read-only retail disc into portable AT1PAK01 game-data.

No compression SDK, unpack-at-startup, external ISO reference or compiled code is
needed by the payload. Run builds inside agent-storage; publication is a rename.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import time
import zlib

MAGIC = b'AT1PAK01'
HEADER = struct.Struct('<8sIIIIQQQQ32s40s')
ENTRY = struct.Struct('<QII')
SECTOR = 2048
BLOCK = 65536
MAX_LOGICAL = 16 << 30
RESERVE = 10 << 30
ISO_BYTES = 3783163904
ISO_SHA256 = 'e35baa27f64b60f05e9abb532b89fce19aedc1a3466c0d5329c77359bcc8cb0e'
ELF_SHA256 = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
BOOT_PROGRAM = 'cdrom0:\\SLPS_256.04;1'
PAYLOAD_NAMES = {'boot.elf', 'disc.at1pak', 'manifest.json'}


def sha_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open('rb') as f:
        for data in iter(lambda: f.read(4 << 20), b''):
            h.update(data)
    return h.hexdigest()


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


def write_pak(source: Path, target: Path) -> dict:
    """Stream the entire logical source once; omit only provably all-zero blocks."""
    logical = source.stat().st_size
    if not 0 < logical <= MAX_LOGICAL or logical % SECTOR:
        raise ValueError('source must be a bounded 2048-byte-sector disc')
    count = (logical + BLOCK - 1) // BLOCK
    data_offset = HEADER.size + count * ENTRY.size
    entries = bytearray()
    h = hashlib.sha256()
    zero_blocks = 0
    before = source.stat()
    with source.open('rb') as src, target.open('xb+') as out:
        out.seek(data_offset)
        for i in range(count):
            data = read_exact(src, min(BLOCK, logical - i * BLOCK))
            h.update(data)
            if data == bytes(len(data)):
                entries += ENTRY.pack(0, 0, 0)
                zero_blocks += 1
            else:
                entries += ENTRY.pack(out.tell(), len(data), zlib.crc32(data))
                out.write(data)
        if src.read(1):
            raise ValueError('source grew during import')
        digest = h.hexdigest()
        out.seek(0)
        out.write(HEADER.pack(MAGIC, 1, 128, SECTOR, BLOCK, logical, count, 128, data_offset, bytes.fromhex(digest), bytes(40)))
        out.write(entries)
        out.flush()
        os.fsync(out.fileno())
    after = source.stat()
    if (before.st_size, before.st_mtime_ns, before.st_ino) != (after.st_size, after.st_mtime_ns, after.st_ino):
        raise ValueError('source changed during import')
    return {'logical_bytes': logical, 'source_sha256': digest, 'blocks': count,
            'zero_blocks': zero_blocks, 'index_bytes': len(entries), 'physical_bytes': target.stat().st_size}


def boot_from_disc(read, logical: int) -> bytes:
    """Read actual ISO9660 root/CNF/BOOT2 through either source or packed reader."""
    pvd = read(16 * SECTOR, SECTOR)
    if pvd[:7] != b'\x01CD001\x01':
        raise ValueError('missing ISO9660 PVD')
    lba, size = struct.unpack_from('<I', pvd, 158)[0], struct.unpack_from('<I', pvd, 166)[0]
    if not 34 <= size <= 16 << 20:
        raise ValueError('invalid root directory size')
    directory = read(lba * SECTOR, size)
    files = {}
    at = 0
    while at < size:
        length = directory[at]
        if not length:
            at = (at // SECTOR + 1) * SECTOR
            continue
        if length < 34 or at + length > size:
            raise ValueError('invalid root directory record')
        record = directory[at:at + length]
        namesize = record[32]
        if 33 + namesize > length:
            raise ValueError('invalid directory name')
        name = record[33:33 + namesize].split(b';')[0]
        if name not in {b'\0', b'\1'}:
            key = name.decode('ascii').upper()
            if key in files:
                raise ValueError('duplicate root member')
            sector, length_bytes = struct.unpack_from('<I', record, 2)[0], struct.unpack_from('<I', record, 10)[0]
            if sector * SECTOR > logical or length_bytes > logical - sector * SECTOR:
                raise ValueError('disc member outside image')
            files[key] = (sector, length_bytes, record[25] & 2)
        at += length

    def member(name, limit):
        sector, n, directory = files[name]
        if directory or not 0 < n <= limit:
            raise ValueError('invalid boot member')
        return read(sector * SECTOR, n)

    config = member('SYSTEM.CNF', 64 << 10).decode('utf-8-sig').rstrip('\0')
    boots = [line.split('=', 1)[1].strip() for line in config.splitlines()
             if '=' in line and line.split('=', 1)[0].strip().upper() == 'BOOT2']
    if boots != [BOOT_PROGRAM]:
        raise ValueError('unsupported/prototype BOOT2 program')
    elf = member('SLPS_256.04', 64 << 20)
    if len(elf) < 52 or elf[:7] != b'\x7fELF\x01\x01\x01' or struct.unpack_from('<H', elf, 18)[0] != 8:
        raise ValueError('not MIPS ELF32')
    if hashlib.sha256(elf).hexdigest() != ELF_SHA256:
        raise ValueError('unsupported/prototype actual boot ELF')
    return elf


def _json_object(pairs):
    result = {}
    for k, v in pairs:
        if k in result:
            raise ValueError('duplicate manifest key')
        result[k] = v
    return result


def validate_game_data_dir(root: Path) -> dict:
    """Strict producer-owned exporter seam: layout, real hashes and full decode.

    The returned manifest.json digest is computed here, never self-declared.
    This verifies byte identity/integrity, not a cryptographic source signature.
    """
    root = Path(root)
    if any(p.is_symlink() for p in (root, *root.parents)) or not root.is_dir():
        raise ValueError('game-data root must be a real directory without symlink ancestors')
    if {p.name for p in root.iterdir()} != PAYLOAD_NAMES:
        raise ValueError('game-data must contain exactly boot.elf, disc.at1pak, manifest.json')
    for name in PAYLOAD_NAMES:
        if (root / name).is_symlink() or not (root / name).is_file():
            raise ValueError('payload must contain regular files only')
    manifest_path = root / 'manifest.json'
    if manifest_path.stat().st_size > 16384:
        raise ValueError('manifest too large')
    raw = manifest_path.read_bytes()
    m = json.loads(raw, object_pairs_hook=_json_object)
    if not isinstance(m, dict) or set(m) != {'schema', 'kind', 'format', 'sector_bytes', 'block_bytes', 'logical_bytes', 'source_sha256', 'boot_program', 'files'}:
        raise ValueError('unknown/incomplete manifest schema')
    fixed = {'schema': 1, 'kind': 'at1-native-game-data', 'format': 'AT1PAK01', 'sector_bytes': SECTOR,
             'block_bytes': BLOCK, 'logical_bytes': ISO_BYTES, 'source_sha256': ISO_SHA256, 'boot_program': BOOT_PROGRAM}
    if any(type(m[k]) is not type(v) or m[k] != v for k, v in fixed.items()):
        raise ValueError('unsupported/prototype manifest identity or geometry')
    if not isinstance(m['files'], list) or len(m['files']) != 2:
        raise ValueError('invalid payload inventory')
    by_name = {}
    for entry in m['files']:
        if not isinstance(entry, dict) or set(entry) != {'path', 'size', 'sha256'} or entry['path'] not in {'boot.elf', 'disc.at1pak'} or entry['path'] in by_name:
            raise ValueError('invalid/duplicate inventory path')
        if type(entry['size']) is not int or entry['size'] <= 0 or not isinstance(entry['sha256'], str):
            raise ValueError('invalid inventory values')
        by_name[entry['path']] = entry
    if (root / 'boot.elf').stat().st_size > 64 << 20:
        raise ValueError('boot ELF too large')
    elf_hash = sha_file(root / 'boot.elf')
    if elf_hash != ELF_SHA256:
        raise ValueError('unsupported/prototype actual boot ELF')
    reader = PakReader(root / 'disc.at1pak')
    try:
        if reader.logical_bytes != ISO_BYTES or reader.source_sha256 != ISO_SHA256:
            raise ValueError('container identity/geometry mismatch')
        pack_hash, roundtrip_hash = reader.hashes()
        if roundtrip_hash != ISO_SHA256:
            raise ValueError('full logical roundtrip SHA mismatch')
        if boot_from_disc(reader.read, reader.logical_bytes) != (root / 'boot.elf').read_bytes():
            raise ValueError('boot.elf differs from packed BOOT2 member')
    finally:
        reader.close()
    actual = [{'path': name, 'size': (root / name).stat().st_size, 'sha256': digest}
              for name, digest in [('boot.elf', elf_hash), ('disc.at1pak', pack_hash)]]
    if any(by_name[e['path']] != e for e in actual):
        raise ValueError('payload hash/size differs from manifest')
    actual.append({'path': 'manifest.json', 'size': len(raw), 'sha256': hashlib.sha256(raw).hexdigest()})
    return {'schema': 1, 'logical_bytes': reader.logical_bytes, 'files': actual}


def build_game_data(source: Path, destination: Path, work: Path, receipt: Path) -> dict:
    source = source.resolve(strict=True)
    before = source.stat()
    if before.st_size != ISO_BYTES:
        raise ValueError('unsupported source size; pinned retail ISO required')
    if destination.exists() or destination.is_symlink():
        raise ValueError('destination exists; refusing overwrite')
    if not work.is_dir() or source == destination:
        raise ValueError('owned work directory required')
    destination.parent.mkdir(parents=True, exist_ok=True)
    if work.stat().st_dev != destination.parent.stat().st_dev:
        raise ValueError('atomic publication requires work and destination on the same filesystem')
    if shutil.disk_usage(work).free < ISO_BYTES + RESERVE:
        raise ValueError('insufficient free space for worst-case pack plus 10 GiB reserve')
    started = time.monotonic()
    stage = work / ('game-data-' + str(os.getpid()))
    stage.mkdir()
    try:
        with source.open('rb') as f:
            def read(offset, size):
                if offset < 0 or size < 0 or offset > ISO_BYTES or size > ISO_BYTES - offset:
                    raise ValueError('disc read out of range')
                f.seek(offset)
                return read_exact(f, size)
            elf = boot_from_disc(read, ISO_BYTES)
        (stage / 'boot.elf').write_bytes(elf)
        stats = write_pak(source, stage / 'disc.at1pak')
        if stats['source_sha256'] != ISO_SHA256:
            raise ValueError('source ISO SHA-256 mismatch; not publishing')
        m = {'schema': 1, 'kind': 'at1-native-game-data', 'format': 'AT1PAK01',
             'sector_bytes': SECTOR, 'block_bytes': BLOCK, 'logical_bytes': ISO_BYTES,
             'source_sha256': ISO_SHA256, 'boot_program': BOOT_PROGRAM,
             'files': [{'path': name, 'size': (stage / name).stat().st_size, 'sha256': sha_file(stage / name)}
                       for name in ['boot.elf', 'disc.at1pak']]}
        (stage / 'manifest.json').write_text(json.dumps(m, indent=2) + '\n', encoding='utf-8')
        validated = validate_game_data_dir(stage)
        after = source.stat()
        if (before.st_size, before.st_mtime_ns, before.st_ino) != (after.st_size, after.st_mtime_ns, after.st_ino):
            raise ValueError('source changed; not publishing')
        # Destination must remain new. Linux renameat2(RENAME_NOREPLACE) avoids
        # the TOCTOU overwrite allowed by ordinary POSIX rename().
        if os.name != 'posix':
            raise ValueError('atomic importer publication currently requires Linux/WSL')
        import ctypes
        libc = ctypes.CDLL(None, use_errno=True)
        rename = libc.renameat2
        rename.argtypes = [ctypes.c_int, ctypes.c_char_p, ctypes.c_int, ctypes.c_char_p, ctypes.c_uint]
        rename.restype = ctypes.c_int
        if rename(-100, os.fsencode(stage), -100, os.fsencode(destination), 1):
            raise OSError(ctypes.get_errno(), 'atomic no-overwrite publication failed')
        result = {'schema': 1, 'destination': str(destination), 'source': str(source),
                  'source_stat_unchanged': True, 'roundtrip_sha256': ISO_SHA256,
                  'verification': 'all logical bytes decoded and hashed; each stored block CRC checked; packed BOOT2 equals boot.elf',
                  **stats, 'payload': validated, 'elapsed_seconds': round(time.monotonic() - started, 3),
                  'builder_sha256': sha_file(Path(__file__))}
        receipt.parent.mkdir(parents=True, exist_ok=True)
        with receipt.open('x', encoding='utf-8') as f:
            f.write(json.dumps(result, indent=2) + '\n')
        return result
    finally:
        if stage.exists():
            shutil.rmtree(stage)  # only this invocation's owned unpublished stage


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--source', type=Path)
    ap.add_argument('--destination', type=Path)
    ap.add_argument('--receipt', type=Path)
    ap.add_argument('--work-dir', type=Path, default=Path(os.environ['AGENT_OUT_DIR']) if 'AGENT_OUT_DIR' in os.environ else None)
    ap.add_argument('--validate', type=Path)
    a = ap.parse_args()
    try:
        if a.validate:
            result = validate_game_data_dir(a.validate)
        else:
            if not all([a.source, a.destination, a.receipt, a.work_dir]):
                ap.error('--source, --destination, --receipt and --work-dir (or AGENT_OUT_DIR) required')
            result = build_game_data(a.source, a.destination, a.work_dir, a.receipt)
    except (ValueError, OSError, KeyError) as e:
        ap.exit(1, str(e) + '\n')
    print(json.dumps(result, indent=2))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
