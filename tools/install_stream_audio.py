#!/usr/bin/env python3
"""Split the verified retail STREAM.AFS into original ADX files for native install."""
from __future__ import annotations

import argparse
from contextlib import contextmanager
import hashlib
import json
import os
from pathlib import Path
import re
import secrets
import struct

COMPONENT_PATH = 'audio/STREAM/STREAM.AFS'
COMPONENT_OFFSET = 1_895_225_344
ARCHIVE_BYTES = 703_291_392
ARCHIVE_SHA256 = 'ed962ae86c218cc2dfa572e029557d144a1079f6e95eb4d1ac5fd3a0853a1def'
COMPAT_FILE = 'stream.layout.bin'
TRACK_CATALOG = 'tracks.at1'
TRACK_RECORD = struct.Struct('<I32s')
COMPAT_BYTES = 26_414
COMPAT_SHA256 = '573d11888a1e631857378a32190252d8d1a48021986edc08f173c9b3938bd0b0'
COUNT = 121
SECTOR = 2048
NAME_ROW_BYTES = 48
CHUNK_BYTES = 1 << 20


def matches_component(path, offset, size, sha256):
    return (path, offset, size, sha256) == (COMPONENT_PATH, COMPONENT_OFFSET, ARCHIVE_BYTES, ARCHIVE_SHA256)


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


def track_catalog(members):
    return b''.join(TRACK_RECORD.pack(size, name.encode('ascii')) for _, size, name in members)


def file_record(name, size, sha):
    return {'path': name, 'size': size, 'sha256': sha}


def receipt(files):
    return {'format': 'at1-installed-stream-v1', 'archive': 0,
            'archive_size': ARCHIVE_BYTES, 'archive_sha256': ARCHIVE_SHA256,
            'members': COUNT, 'files': files}


def copy_and_hash(source, size, archive_hash, dest=None, logical_hash=None):
    file_hash = hashlib.sha256()
    while size:
        data = exact(source, min(size, CHUNK_BYTES))
        if dest is not None:
            dest.write(data)
        file_hash.update(data)
        archive_hash.update(data)
        if logical_hash is not None:
            logical_hash.update(data)
        size -= len(data)
    return file_hash.hexdigest()


def create_file(root, name, created):
    fd = os.open(name, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW, 0o600, dir_fd=root)
    created.append(name)
    return os.fdopen(fd, 'wb')


def unpack(read, output, logical_hash=None):
    """Read bounded archive-relative ranges and emit the installed track bank."""
    rows, at, count = header_info(read(0, SECTOR))
    members = names_for(rows, read(at, count))
    digest = hashlib.sha256()
    compat = bytearray()
    files = []
    end = 0
    for ordinal, (offset, size, name) in enumerate(members):
        gap = read(end, offset - end)
        compat.extend(gap)
        digest.update(gap)
        if logical_hash is not None:
            logical_hash.update(gap)
        track_hash = hashlib.sha256()
        with output(name) as track:
            for cursor in range(0, size, CHUNK_BYTES):
                data = read(offset + cursor, min(CHUNK_BYTES, size - cursor))
                digest.update(data)
                track_hash.update(data)
                if logical_hash is not None:
                    logical_hash.update(data)
                track.write(data)
            track.flush()
            os.fsync(track.fileno())
        sha = track_hash.hexdigest()
        files.append(file_record(name, size, sha) | {'member': ordinal, 'offset': offset})
        end = offset + size
    tail = read(end, ARCHIVE_BYTES - end)
    compat.extend(tail)
    compat = bytes(compat)
    digest.update(tail)
    if logical_hash is not None:
        logical_hash.update(tail)
    if digest.hexdigest() != ARCHIVE_SHA256 or from_complement(compat) != members:
        raise ValueError('unsupported retail STREAM.AFS content')
    for filename, data in ((COMPAT_FILE, compat), (TRACK_CATALOG, track_catalog(members))):
        with output(filename) as out:
            out.write(data)
            out.flush()
            os.fsync(out.fileno())
        files.append(file_record(filename, len(data), hashlib.sha256(data).hexdigest()))
    return compat, receipt(files)


def install(source_path, destination):
    from asset_filesystem import parent_fd, regular_at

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
    from asset_filesystem import rename_new, sync_directory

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
        if os.fstat(source.fileno()).st_size != ARCHIVE_BYTES:
            raise ValueError('unsupported STREAM.AFS size')
        def read(offset, count):
            source.seek(offset)
            return exact(source, count)
        _, answer = unpack(read, lambda filename: create_file(stage, filename, created))
        sync_directory(stage)
        if not os.path.samestat(os.stat(stage_name, dir_fd=parent, follow_symlinks=False), os.fstat(stage)):
            raise ValueError('stream staging identity changed')
        rename_new(parent, stage_name, name)
        published = True
        if not os.path.samestat(os.stat(name, dir_fd=parent, follow_symlinks=False), os.fstat(stage)):
            raise ValueError('stream publication identity changed')
        sync_directory(parent)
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


class InstalledStream:
    """One AFS projection shared by loose-directory and ZIP verification."""

    def __init__(self, compat):
        self.compat = compat
        self.members = from_complement(compat)
        self.catalog = track_catalog(self.members)
        self.files = {name: size for _, size, name in self.members} | {
            COMPAT_FILE: COMPAT_BYTES, TRACK_CATALOG: len(self.catalog)}


    def verify(self, open_track, logical_hash=None):
        digest = hashlib.sha256()
        files = []
        def update_gap(gap):
            digest.update(gap)
            if logical_hash is not None:
                logical_hash.update(gap)
        end = gap_at = 0
        for ordinal, (offset, size, name) in enumerate(self.members):
            gap_end = gap_at + offset - end
            update_gap(self.compat[gap_at:gap_end])
            gap_at = gap_end
            with open_track(name, size) as track:
                sha = copy_and_hash(track, size, digest, logical_hash=logical_hash)
                if track.read(1):
                    raise ValueError(f'installed track grew: {name}')
            files.append(file_record(name, size, sha) | {'member': ordinal, 'offset': offset})
            end = offset + size
        update_gap(self.compat[gap_at:])
        if digest.hexdigest() != ARCHIVE_SHA256:
            raise ValueError('installed streams do not reconstruct the retail STREAM.AFS digest')
        with open_track(TRACK_CATALOG, len(self.catalog)) as stream:
            if stream.read(len(self.catalog) + 1) != self.catalog:
                raise ValueError('installed track catalog differs from the imported music')
        return receipt(files + [file_record(COMPAT_FILE, COMPAT_BYTES, COMPAT_SHA256),
                                file_record(TRACK_CATALOG, len(self.catalog), hashlib.sha256(self.catalog).hexdigest())])


def validate(path):
    from asset_filesystem import directory_fd, regular_at

    root = directory_fd(path)
    try:
        with regular_at(root, COMPAT_FILE) as f:
            bank = InstalledStream(f.read(COMPAT_BYTES + 1))
        if set(os.listdir(root)) != set(bank.files):
            raise ValueError('installed stream contains missing or unexpected files')

        @contextmanager
        def open_track(name, size):
            with regular_at(root, name) as track:
                if os.fstat(track.fileno()).st_size != size:
                    raise ValueError(f'wrong installed size: {name}')
                yield track

        return bank.verify(open_track)
    finally:
        os.close(root)


def upgrade_catalog(path):
    """Publish the native cue table from the authenticated previous import."""
    from asset_filesystem import directory_fd, regular_at, sync_directory, write_new
    root = directory_fd(path)
    temp = '.at1-cues-' + secrets.token_hex(16)
    try:
        with regular_at(root, COMPAT_FILE) as stream:
            catalog = track_catalog(from_complement(stream.read(COMPAT_BYTES + 1)))
        write_new(root, temp, catalog)
        try:
            try:
                os.link(temp, TRACK_CATALOG, src_dir_fd=root, dst_dir_fd=root, follow_symlinks=False)
            except FileExistsError:
                with regular_at(root, TRACK_CATALOG) as current:
                    if current.read(len(catalog) + 1) != catalog:
                        raise ValueError('existing music catalog differs from the authenticated import')
        finally:
            os.unlink(temp, dir_fd=root)
        sync_directory(root)
        return file_record(TRACK_CATALOG, len(catalog), hashlib.sha256(catalog).hexdigest())
    finally:
        os.close(root)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument('--source', type=Path, help='unchanged retail STREAM.AFS regular file')
    mode.add_argument('--upgrade-catalog', type=Path, help='add the cue table to an existing installed music directory')
    mode.add_argument('--validate', type=Path, help='verify an already installed STREAM.AFS directory')
    parser.add_argument('--output', type=Path, help='fresh output directory in an existing parent')
    args = parser.parse_args(argv)
    if (args.source is None) != (args.output is None):
        parser.error('--output must be used with --source')
    try:
        if args.upgrade_catalog:
            result = upgrade_catalog(args.upgrade_catalog)
        elif args.validate:
            result = validate(args.validate)
        else:
            result = install(args.source, args.output)
    except (OSError, ValueError) as exc:
        parser.exit(2, f'installed music: {exc}\n')
    print(json.dumps(result, indent=2))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
