#!/usr/bin/env python3
"""Split the pinned retail RPK.BIN into source-named files without decoding them."""
from __future__ import annotations

import argparse
from bisect import bisect_right
from contextlib import contextmanager, nullcontext
import hashlib
import json
import os
from pathlib import Path
import re
import secrets
import shutil
import stat
import struct

COMPONENT_PATH = 'assets/RPK.BIN'
PHYSICAL_PATH = 'assets/rpk'
COMPONENT_OFFSET = 528_592_896
ARCHIVE_BYTES = 1_366_632_448
ARCHIVE_SHA256 = 'd8de9ee3f846e7e5db2561a25f355742c118916fe08815731a21be607e3c7784'
ELF_BYTES = 9_974_324
ELF_SHA256 = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
ELF_TABLE_OFFSET = 0x2e7d88
# Exact file offset, VA and file-backed size of the pinned ELF's load segment.
ELF_LOAD = (0x1000, 0x100000, 9_938_616)
COUNT = 2_805
SECTOR = 2_048
CHUNK_BYTES = 1 << 20
MAGIC = b'AT1RPK01\n'
COMPAT_FILE = 'rpk.layout.bin'
TABLE_BYTES = 105_250
GAP_BYTES = 2_182_512
COMPAT_BYTES = TABLE_BYTES + GAP_BYTES
COMPAT_SHA256 = 'b738b5a0b108880637301bca08390803ab7ca1d21b91e70a77fdf7211c1aea5d'
SEGMENT = re.compile(r'[A-Za-z0-9_][A-Za-z0-9_.-]{0,254}\Z')
DEVICE = re.compile(r'(?:CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])\Z')
DECIMAL = re.compile(rb'(?:0|[1-9][0-9]{0,9})\Z')


def matches_component(path, offset, size, sha256):
    return (path, offset, size, sha256) == (COMPONENT_PATH, COMPONENT_OFFSET, ARCHIVE_BYTES, ARCHIVE_SHA256)


def _tree(paths):
    root = {}
    for path in paths:
        parts = path.split('/')
        if len(parts) > 18:
            raise ValueError('RPK source name too deep')
        node = root
        for i, part in enumerate(parts):
            if (not SEGMENT.fullmatch(part) or part.endswith('.')
                    or DEVICE.fullmatch(part.partition('.')[0].upper())):
                raise ValueError(f'unsafe RPK source name: {path!r}')
            key = part.lower()
            leaf = i == len(parts) - 1
            if key not in node:
                node[key] = (part, None if leaf else {})
            elif leaf or node[key][0] != part or node[key][1] is None:
                raise ValueError(f'duplicate, case-colliding or aliasing RPK path: {path!r}')
            if not leaf:
                node = node[key][1]
    return root


def _check_rows(rows):
    if len(rows) != COUNT:
        raise ValueError('wrong retail RPK member count')
    end = covered = 0
    for at, size, name in rows:
        if not end <= at < ARCHIVE_BYTES or at % SECTOR or not 0 < size <= ARCHIVE_BYTES - at:
            raise ValueError(f'unordered, overlapping or out-of-bounds RPK member: {name!r}')
        end = at + size
        covered += size
    if covered + GAP_BYTES != ARCHIVE_BYTES:
        raise ValueError('wrong RPK gap geometry')
    _tree([*(name for _, _, name in rows), COMPAT_FILE])


def _elf_rows(elf):
    if len(elf) != ELF_BYTES or hashlib.sha256(elf).hexdigest() != ELF_SHA256:
        raise ValueError('unsupported actual boot ELF for installed RPK')
    load_start, va, load_size = ELF_LOAD
    rows = []
    for i in range(COUNT):
        pointer, sector, size = struct.unpack_from('<III', elf, ELF_TABLE_OFFSET + i * 12)
        if not va <= pointer < va + load_size:
            raise ValueError('RPK string pointer outside pinned ELF segment')
        at = load_start + pointer - va
        end = elf.find(b'\0', at, min(at + 4096, load_start + load_size))
        if end < 0:
            raise ValueError('unterminated RPK member name')
        rows.append((sector * SECTOR, size, elf[at:end].decode('ascii')))
    _check_rows(rows)
    return rows


def _encode_rows(rows):
    return MAGIC + ''.join(f'{at}\t{size}\t{name}\n' for at, size, name in rows).encode('ascii')


def _decode_rows(table):
    if not table.startswith(MAGIC) or not table.endswith(b'\n'):
        raise ValueError('bad installed RPK table framing')
    rows = []
    for row in table[len(MAGIC):-1].split(b'\n'):
        at, size, name = row.split(b'\t')
        if not DECIMAL.fullmatch(at) or not DECIMAL.fullmatch(size):
            raise ValueError('bad RPK extent decimal')
        rows.append((int(at), int(size), name.decode('ascii')))
    _check_rows(rows)
    return rows


def _file_record(path, size, sha):
    return {'path': path, 'size': size, 'sha256': sha}


def _receipt(files):
    return {'format': 'at1-installed-rpk-v1', 'archive_size': ARCHIVE_BYTES,
            'archive_sha256': ARCHIVE_SHA256, 'elf_sha256': ELF_SHA256,
            'members': COUNT, 'files': files + [_file_record(COMPAT_FILE, COMPAT_BYTES, COMPAT_SHA256)]}


def _exact(data, count):
    if len(data) != count:
        raise ValueError('short read while verifying original RPK bytes')
    return data


def _copy(read, at, size, archive_hash, logical_hash, write=None):
    digest = hashlib.sha256()
    end = at + size
    while at < end:
        n = min(CHUNK_BYTES, end - at)
        chunk = _exact(read(at, n), n)
        digest.update(chunk)
        archive_hash.update(chunk)
        if logical_hash is not None:
            logical_hash.update(chunk)
        if write is not None:
            write(chunk)
        at += n
    return digest.hexdigest()


def plan_original(read, elf, output=None, logical_hash=None):
    """Stream authentic sector-relative slices in logical order, hashing them once.

    read(offset, count) returns exactly count archive-relative bytes (<= 1 MiB).
    output(name), if supplied, yields a fresh writable binary stream in a private
    stage which the caller must discard on failure. No output means only the
    bounded compatibility bytes and slice records are retained for ZIP export.
    """
    rows = _elf_rows(elf)
    compat = bytearray(_encode_rows(rows))
    if len(compat) != TABLE_BYTES:
        raise ValueError('wrong retail RPK table size')
    digest = hashlib.sha256()
    files = []
    end = 0
    for at, size, name in rows:
        _copy(read, end, at - end, digest, logical_hash, compat.extend)
        with (output(name) if output is not None else nullcontext()) as dest:
            sha = _copy(read, at, size, digest, logical_hash, None if dest is None else dest.write)
        files.append(_file_record(name, size, sha) | {'offset': at})
        end = at + size
    _copy(read, end, ARCHIVE_BYTES - end, digest, logical_hash, compat.extend)
    if (digest.hexdigest() != ARCHIVE_SHA256 or len(compat) != COMPAT_BYTES
            or hashlib.sha256(compat).hexdigest() != COMPAT_SHA256):
        raise ValueError('unsupported retail RPK content or compatibility digest')
    raw = bytes(compat)
    if output is not None:
        with output(COMPAT_FILE) as dest:
            dest.write(raw)
    return raw, _receipt(files)


def scan_original(source, elf, output=None, logical_hash=None):
    """The same plan for a seekable original RPK regular-file stream."""
    if source.seek(0, os.SEEK_END) != ARCHIVE_BYTES:
        raise ValueError('unsupported retail RPK size')
    source.seek(0)
    def read(at, count):
        if source.tell() != at:
            source.seek(at)
        return source.read(count)
    return plan_original(read, elf, output, logical_hash)


class InstalledRpk:
    """Shared offline projection for loose and ZIP readers; no member buffering."""
    def __init__(self, compat):
        if len(compat) != COMPAT_BYTES or hashlib.sha256(compat).hexdigest() != COMPAT_SHA256:
            raise ValueError('wrong installed RPK compatibility size or SHA-256')
        self.compat = compat
        self.members = tuple(_decode_rows(compat[:TABLE_BYTES]))
        self.files = {name: size for _, size, name in self.members} | {COMPAT_FILE: COMPAT_BYTES}
        self._ends = []
        self._gap_ends = []
        end, gap_end = 0, TABLE_BYTES
        for at, size, _ in [*self.members, (ARCHIVE_BYTES, 0, None)]:
            gap_end += at - end
            end = at + size
            self._gap_ends.append(gap_end)
            self._ends.append(end)

    def read(self, offset, count, open_member):
        if not 0 <= offset <= ARCHIVE_BYTES or not 0 <= count <= ARCHIVE_BYTES - offset:
            raise ValueError('installed RPK range out of bounds')
        i = bisect_right(self._ends, offset)
        result = bytearray()
        while count:
            at, size, name = self.members[i] if i < COUNT else (ARCHIVE_BYTES, 0, None)
            if offset < at:
                n = min(count, at - offset)
                gap_at = self._gap_ends[i] - (at - offset)
                result.extend(self.compat[gap_at:gap_at+n])
            else:
                n = min(count, self._ends[i] - offset)
                with open_member(name, size) as member:
                    member.seek(offset - at)
                    result.extend(_exact(member.read(n), n))
                if offset + n == self._ends[i]:
                    i += 1
            offset += n
            count -= n
        return bytes(result)

    def verify(self, open_member, logical_hash=None):
        digest = hashlib.sha256()
        files = []
        gap_at = TABLE_BYTES
        for i, (at, size, name) in enumerate(self.members):
            self._hash_gap(digest, logical_hash, gap_at, self._gap_ends[i])
            gap_at = self._gap_ends[i]
            with open_member(name, size) as member:
                sha = _copy(lambda _, n: member.read(n), 0, size, digest, logical_hash)
                if member.read(1):
                    raise ValueError(f'installed RPK member grew: {name}')
            files.append(_file_record(name, size, sha) | {'offset': at})
        self._hash_gap(digest, logical_hash, gap_at, self._gap_ends[-1])
        if digest.hexdigest() != ARCHIVE_SHA256:
            raise ValueError('installed RPK files do not reconstruct the retail archive digest')
        return _receipt(files)

    def _hash_gap(self, digest, logical_hash, at, end):
        gap = memoryview(self.compat)[at:end]
        digest.update(gap)
        if logical_hash is not None:
            logical_hash.update(gap)


def _stamp(info):
    return info.st_dev, info.st_ino, info.st_size, info.st_mtime_ns, info.st_ctime_ns


def _new_member(root, path):
    # path came from the fully checked, digest-pinned ELF projection.
    parts = path.split('/')
    parent = os.dup(root)
    try:
        for part in parts[:-1]:
            try:
                os.mkdir(part, 0o700, dir_fd=parent)
            except FileExistsError:
                pass
            child = os.open(part, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW, dir_fd=parent)
            os.close(parent)
            parent = child
        return os.fdopen(os.open(parts[-1], os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW,
                               0o600, dir_fd=parent), 'wb')
    finally:
        os.close(parent)


def install(source_path, elf_path, destination):
    from asset_filesystem import parent_fd, regular_at, rename_new, sync_directory

    @contextmanager
    def source_file(path):
        parent, name = parent_fd(path)
        try:
            with regular_at(parent, name) as source:
                before = _stamp(os.fstat(source.fileno()))
                yield source
                if (before != _stamp(os.fstat(source.fileno())) or
                        before != _stamp(os.stat(name, dir_fd=parent, follow_symlinks=False))):
                    raise ValueError(f'RPK source changed while splitting: {path}')
        finally:
            os.close(parent)

    parent, name = parent_fd(destination)
    stage_name = '.at1-rpk-' + secrets.token_hex(12)
    stage = None
    published = created = False
    try:
        try:
            os.stat(name, dir_fd=parent, follow_symlinks=False)
        except FileNotFoundError:
            pass
        else:
            raise FileExistsError(f'output already exists: {name}')
        os.mkdir(stage_name, 0o700, dir_fd=parent)
        created = True
        stage = os.open(stage_name, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW, dir_fd=parent)

        @contextmanager
        def emit(path):
            with _new_member(stage, path) as dest:
                yield dest
                dest.flush()
                os.fsync(dest.fileno())

        with source_file(source_path) as source, source_file(elf_path) as elf:
            _, receipt = scan_original(source, elf.read(ELF_BYTES + 1), output=emit)
        sync_directory(stage, recursive=True)
        if not os.path.samestat(os.stat(stage_name, dir_fd=parent, follow_symlinks=False), os.fstat(stage)):
            raise ValueError('RPK staging identity changed')
        rename_new(parent, stage_name, name)
        published = True
        if not os.path.samestat(os.stat(name, dir_fd=parent, follow_symlinks=False), os.fstat(stage)):
            raise ValueError('RPK publication identity changed')
        sync_directory(parent)
        return receipt
    finally:
        try:
            if created and not published and stage is not None and os.path.samestat(
                    os.stat(stage_name, dir_fd=parent, follow_symlinks=False), os.fstat(stage)):
                shutil.rmtree(stage_name, dir_fd=parent)
        finally:
            if stage is not None:
                os.close(stage)
            os.close(parent)


def _check_roster(root, tree):
    if set(os.listdir(root)) != {name for name, _ in tree.values()}:
        raise ValueError('missing or unexpected installed RPK paths')
    for name, children in tree.values():
        if children is None:
            if not stat.S_ISREG(os.stat(name, dir_fd=root, follow_symlinks=False).st_mode):
                raise ValueError('installed RPK path is not a regular file')
        else:
            child = os.open(name, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW, dir_fd=root)
            try:
                _check_roster(child, children)
            finally:
                os.close(child)


def validate(path):
    from asset_filesystem import directory_fd, regular_at
    root = directory_fd(path)
    try:
        with regular_at(root, COMPAT_FILE) as stream:
            bank = InstalledRpk(stream.read(COMPAT_BYTES + 1))
        _check_roster(root, _tree(bank.files))

        @contextmanager
        def open_member(name, size):
            with regular_at(root, name) as member:
                before = _stamp(os.fstat(member.fileno()))
                if before[2] != size:
                    raise ValueError(f'wrong installed RPK member size: {name}')
                yield member
                if before != _stamp(os.fstat(member.fileno())):
                    raise ValueError(f'installed RPK member changed during verification: {name}')

        return bank.verify(open_member)
    finally:
        os.close(root)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument('--source', type=Path, help='read-only retail RPK.BIN')
    mode.add_argument('--validate', type=Path, help='verify a split RPK directory offline')
    parser.add_argument('--elf', type=Path, help='matching read-only retail boot ELF')
    parser.add_argument('--output', type=Path, help='new RPK directory in an existing parent')
    args = parser.parse_args(argv)
    if (args.source is not None and (args.elf is None or args.output is None)) or (
            args.validate is not None and (args.elf is not None or args.output is not None)):
        parser.error('--elf and --output are required with --source and forbidden with --validate')
    try:
        result = validate(args.validate) if args.validate is not None else install(args.source, args.elf, args.output)
    except (OSError, ValueError) as exc:
        parser.exit(2, f'installed RPK: {exc}\n')
    print(json.dumps(result, indent=2))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
