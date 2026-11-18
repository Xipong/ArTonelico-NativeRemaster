#!/usr/bin/env python3
"""Split the verified retail STREAM.AFS into original ADX files for native install."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import secrets
import struct

from asset_filesystem import directory_fd, parent_fd, regular_at, rename_new

ARCHIVE_BYTES = 703_291_392
ARCHIVE_SHA256 = 'ed962ae86c218cc2dfa572e029557d144a1079f6e95eb4d1ac5fd3a0853a1def'
COMPAT_FILE = 'stream.layout.bin'
COMPAT_BYTES = 26_414
COMPAT_SHA256 = '573d11888a1e631857378a32190252d8d1a48021986edc08f173c9b3938bd0b0'
COUNT = 121
SECTOR = 2048
NAME_ROW_BYTES = 48
CHUNK_BYTES = 1 << 20


def exact(stream, count):
    data = stream.read(count)
    if len(data) != count:
        raise ValueError('short read while verifying original music bytes')
    return data


def header_info(header):
    if len(header) != SECTOR or struct.unpack_from('<4sI', header) != (b'AFS\0', COUNT):
        raise ValueError('not the supported retail stream header')
    rows = tuple(struct.iter_unpack('<II', header[8:8 + 8 * COUNT]))
    name_at, name_size = struct.unpack_from('<II', header, 8 + 8 * COUNT)
    if (name_size != COUNT * NAME_ROW_BYTES or not ARCHIVE_BYTES - COMPAT_BYTES <= name_at
            <= ARCHIVE_BYTES - name_size):
        raise ValueError('invalid retail AFS filename table')
    end = 0
    total = 0
    for offset, size in rows:
        if offset < end or offset % SECTOR or not 0 < size <= name_at - offset:
            raise ValueError('invalid AFS member interval')
        end = offset + size
        total += size
    if rows[0][0] != SECTOR or ARCHIVE_BYTES - total != COMPAT_BYTES:
        raise ValueError('invalid AFS complement geometry')
    return rows, name_at, name_size


def names_for(rows, names):
    if len(names) != COUNT * NAME_ROW_BYTES:
        raise ValueError('incomplete AFS filename table')
    found = set()
    result = []
    for ordinal, (offset, size) in enumerate(rows):
        start = ordinal * NAME_ROW_BYTES
        name, separator, _ = names[start:start + 32].partition(b'\0')
        if not separator or not re.fullmatch(rb'[a-zA-Z0-9_][a-zA-Z0-9_.-]*\.adx', name):
            raise ValueError(f'invalid AFS filename at ordinal {ordinal}')
        folded = name.lower()
        if folded in found:
            raise ValueError(f'duplicate AFS filename at ordinal {ordinal}')
        found.add(folded)
        result.append((offset, size, name.decode('ascii')))
    return result


def from_complement(compat):
    if len(compat) != COMPAT_BYTES or hashlib.sha256(compat).hexdigest() != COMPAT_SHA256:
        raise ValueError('retail AFS complement SHA-256 mismatch')
    rows, at, count = header_info(compat[:SECTOR])
    pos = COMPAT_BYTES - (ARCHIVE_BYTES - at)
    return names_for(rows, compat[pos:pos + count])


def file_record(name, size, sha):
    return {'path': name, 'size': size, 'sha256': sha}


def receipt(files):
    return {'format': 'at1-installed-stream-v1', 'archive': 0,
            'archive_size': ARCHIVE_BYTES, 'archive_sha256': ARCHIVE_SHA256,
            'members': COUNT, 'files': files}


def copy_and_hash(source, size, archive_hash, dest=None):
    file_hash = hashlib.sha256()
    while size:
        data = exact(source, min(size, CHUNK_BYTES))
        if dest is not None:
            dest.write(data)
        file_hash.update(data)
        archive_hash.update(data)
        size -= len(data)
    return file_hash.hexdigest()


def create_file(root, name, created):
    fd = os.open(name, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW, 0o600, dir_fd=root)
    created.append(name)
    return os.fdopen(fd, 'wb')


def split_into(source, root, created):
    if os.fstat(source.fileno()).st_size != ARCHIVE_BYTES:
        raise ValueError('unsupported STREAM.AFS size')
    rows, at, count = header_info(exact(source, SECTOR))
    source.seek(at)
    members = names_for(rows, exact(source, count))
    source.seek(0)
    digest = hashlib.sha256()
    compat = bytearray()
    files = []
    end = 0
    for ordinal, (offset, size, name) in enumerate(members):
        gap = exact(source, offset - end)
        compat.extend(gap)
        digest.update(gap)
        with create_file(root, name, created) as track:
            sha = copy_and_hash(source, size, digest, track)
            track.flush()
            os.fsync(track.fileno())
        files.append(file_record(name, size, sha) | {'member': ordinal, 'offset': offset})
        end = offset + size
    tail = exact(source, ARCHIVE_BYTES - end)
    compat.extend(tail)
    compat = bytes(compat)
    digest.update(tail)
    if source.read(1) or digest.hexdigest() != ARCHIVE_SHA256 or from_complement(compat) != members:
        raise ValueError('unsupported retail STREAM.AFS content')
    with create_file(root, COMPAT_FILE, created) as out:
        out.write(compat)
        out.flush()
        os.fsync(out.fileno())
    return receipt(files + [file_record(COMPAT_FILE, COMPAT_BYTES, COMPAT_SHA256)])


def install(source_path, destination):
    source_parent, source_name = parent_fd(source_path)
    try:
        with regular_at(source_parent, source_name) as source:
            parent, name = parent_fd(destination)
            try:
                return publish(source, parent, name)
            finally:
                os.close(parent)
    finally:
        os.close(source_parent)


def publish(source, parent, name):
    try:
        os.stat(name, dir_fd=parent, follow_symlinks=False)
    except FileNotFoundError:
        pass
    else:
        raise FileExistsError(f'output already exists: {name}')
    stage_name = '.at1-stream-' + secrets.token_hex(16)
    os.mkdir(stage_name, 0o700, dir_fd=parent)
    stage = os.open(stage_name, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW, dir_fd=parent)
    created = []
    published = False
    try:
        answer = split_into(source, stage, created)
        os.fsync(stage)
        if not os.path.samestat(os.stat(stage_name, dir_fd=parent, follow_symlinks=False), os.fstat(stage)):
            raise ValueError('stream staging identity changed')
        rename_new(parent, stage_name, name)
        published = True
        if not os.path.samestat(os.stat(name, dir_fd=parent, follow_symlinks=False), os.fstat(stage)):
            raise ValueError('stream publication identity changed')
        os.fsync(parent)
        return answer
    finally:
        try:
            if not published and os.path.samestat(os.stat(stage_name, dir_fd=parent, follow_symlinks=False), os.fstat(stage)):
                # Only files created in this fresh private directory; never
                # recurse into unrecognized paths or touch an existing install.
                for path in reversed(created):
                    os.unlink(path, dir_fd=stage)
                os.rmdir(stage_name, dir_fd=parent)
        finally:
            os.close(stage)


def validate(path):
    root = directory_fd(path)
    try:
        with regular_at(root, COMPAT_FILE) as f:
            compat = f.read(COMPAT_BYTES + 1)
        members = from_complement(compat)
        if set(os.listdir(root)) != {COMPAT_FILE, *(name for _, _, name in members)}:
            raise ValueError('installed stream contains missing or unexpected files')
        digest = hashlib.sha256()
        files = []
        end = gap_at = 0
        for ordinal, (offset, size, name) in enumerate(members):
            gap_end = gap_at + offset - end
            digest.update(compat[gap_at:gap_end])
            gap_at = gap_end
            with regular_at(root, name) as track:
                if os.fstat(track.fileno()).st_size != size:
                    raise ValueError(f'wrong installed size: {name}')
                sha = copy_and_hash(track, size, digest)
                if track.read(1):
                    raise ValueError(f'installed track grew: {name}')
            files.append(file_record(name, size, sha) | {'member': ordinal, 'offset': offset})
            end = offset + size
        digest.update(compat[gap_at:])
        if digest.hexdigest() != ARCHIVE_SHA256:
            raise ValueError('installed streams do not reconstruct the retail STREAM.AFS digest')
        return receipt(files + [file_record(COMPAT_FILE, COMPAT_BYTES, COMPAT_SHA256)])
    finally:
        os.close(root)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument('--source', type=Path, help='unchanged retail STREAM.AFS regular file')
    mode.add_argument('--validate', type=Path, help='verify an already installed STREAM.AFS directory')
    parser.add_argument('--output', type=Path, help='fresh output directory in an existing parent')
    args = parser.parse_args(argv)
    if (args.source is None) != (args.output is None):
        parser.error('--output must be used with --source')
    try:
        result = validate(args.validate) if args.validate is not None else install(args.source, args.output)
    except (OSError, ValueError) as exc:
        parser.exit(2, f'installed music: {exc}\n')
    print(json.dumps(result, indent=2))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
