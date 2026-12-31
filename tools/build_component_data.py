#!/usr/bin/env python3
"""Split the pinned retail ISO into PC components and verify offline.

Linux/WSL, standard library only. The importer authenticates the source ISO,
then installs game files and the source fragments needed for their final sectors.
"""
from __future__ import annotations

import argparse
from contextlib import contextmanager
import hashlib
import json
import os
from pathlib import Path
import re
import stat
from typing import NamedTuple

from asset_filesystem import (directory_fd, new_file_at, parent_fd, regular_at,
                              staged_directory, sync_directory, synced_output, write_new,
                              portable_name, portable_tree, file_stamp)
from at1_iso_root import BOOT_PROGRAM, ELF_SHA256, ISO_BYTES, ISO_SHA256, SOURCE_INDEX_SHA256, SECTOR, read_exact
import install_rpk_assets as rpk
import install_stream_audio as streams
import program_image

LAYOUT = 'disc.at1layout'
MANIFEST = 'manifest.json'
FORMAT = 'AT1LAY01'
MAX_INDEX = 1 << 20
MAX_MANIFEST = 2 << 20
MAX_ROWS = 4096
MAX_DEPTH = 16
MAX_DIRECTORY_BYTES = 16 << 20
MAX_CNF = 64 << 10
MAX_ELF = 64 << 20
CHUNK = 1 << 20
_SHA = re.compile(r'[0-9a-f]{64}\Z')
_DECIMAL = re.compile(r'(?:0|[1-9][0-9]{0,10})\Z')


class Extent(NamedTuple):
    offset: int
    size: int
    path: str


def _both(data, offset, width):
    le = int.from_bytes(data[offset:offset+width], 'little')
    be = int.from_bytes(data[offset+width:offset+2*width], 'big')
    if le != be:
        raise ValueError('ISO9660 both-endian fields disagree')
    return le


def _record(record, logical):
    if len(record) < 34 or record[0] != len(record) or not record[32]:
        raise ValueError('invalid ISO9660 directory record length')
    n = record[32]
    end = 33 + n
    padding = n % 2 == 0
    if end + padding > len(record) or (padding and record[end]):
        raise ValueError('invalid ISO9660 name length/padding')
    if record[25] & 128:
        raise ValueError('unsupported ISO9660 multi-extent record')
    if record[26] or record[27]:
        raise ValueError('unsupported ISO9660 interleaved record')
    if record[1] or record[25] not in (0, 2) or _both(record, 28, 2) != 1:
        raise ValueError('unsupported ISO9660 record flags, attributes or volume')
    offset = _both(record, 2, 4) * SECTOR
    size = _both(record, 10, 4)
    if offset < 18 * SECTOR or offset > logical or not 0 < size <= logical - offset:
        raise ValueError('ISO9660 empty or out-of-bounds extent')
    # The optional system-use bytes are not interpreted; they're copied in gaps.
    return record[33:end], offset, size, record[25] == 2


def _component_path(parts):
    first, *rest = parts
    if not rest:
        result = {'SLPS_256.04': 'boot.elf', 'SYSTEM.CNF': 'system/SYSTEM.CNF', 'RPK.BIN': 'assets/RPK.BIN'}.get(first)
        if result:
            return result
    else:
        prefix = {'MODULES': 'system/MODULES', 'MOVIE': 'movies', 'VPACK': 'audio/voice', 'SOUND': 'audio'}.get(first)
        if prefix:
            return '/'.join([prefix, *rest])
    raise ValueError(f'unmapped ISO9660 member: {"/".join(parts)}')


def _disc_plan(read, logical):
    """Parse only the supported retail primary volume and return exact byte extents."""
    if logical != ISO_BYTES or logical < 18 * SECTOR or logical % SECTOR:
        raise ValueError('unsupported source size; pinned retail logical disc required')
    pvd = read(16 * SECTOR, SECTOR)
    if pvd[:7] != b'\x01CD001\x01' or read(17 * SECTOR, 7) != b'\xffCD001\x01':
        raise ValueError('expected single ISO9660 primary volume and terminator')
    if (_both(pvd, 80, 4) * SECTOR != logical or _both(pvd, 120, 2) != 1
            or _both(pvd, 124, 2) != 1 or _both(pvd, 128, 2) != SECTOR):
        raise ValueError('unsupported ISO9660 volume geometry or multi-volume disc')
    root = _record(pvd[156:156+pvd[156]], logical)
    if root[0] != b'\x00' or not root[3] or pvd[156] != 34:
        raise ValueError('invalid ISO9660 primary root record')

    files, occupied, visited = [], [], set()
    walked_bytes = 0

    def walk(parts, offset, size, parent):
        nonlocal walked_bytes
        walked_bytes += size
        if offset in visited:
            raise ValueError('ISO9660 aliased directory extent')
        if len(parts) >= MAX_DEPTH or walked_bytes > MAX_DIRECTORY_BYTES:
            raise ValueError('ISO9660 directory walk limit exceeded')
        visited.add(offset)
        occupied.append((offset, offset+size))
        dots = {}
        names = set()
        for block in range(offset, offset+size, SECTOR):
            chunk = read(block, min(SECTOR, offset+size-block))
            at = 0
            while at < len(chunk):
                width = chunk[at]
                if not width:
                    if any(chunk[at:]):
                        raise ValueError('nonzero ISO9660 directory padding')
                    break
                if at + width > len(chunk):
                    raise ValueError('ISO9660 directory record crosses sector or directory bounds')
                raw, start, length, directory = _record(chunk[at:at+width], logical)
                at += width
                if raw in (b'\x00', b'\x01'):
                    expected = (offset, size) if raw == b'\x00' else parent
                    if raw in dots or not directory or (start, length) != expected:
                        raise ValueError('invalid ISO9660 dot directory reference')
                    dots[raw] = True
                    continue
                name = raw.decode('ascii')
                if not directory:
                    if not name.endswith(';1'):
                        raise ValueError('unsupported ISO9660 file name/version')
                    name = name[:-2]
                folded = name.lower()
                if not portable_name(name) or folded in names:
                    raise ValueError('unsafe, duplicate or case-colliding ISO9660 name')
                names.add(folded)
                if len(occupied) >= MAX_ROWS:
                    raise ValueError('too many ISO9660 extents')
                if directory:
                    if not parts and name not in {'MODULES', 'MOVIE', 'VPACK', 'SOUND'}:
                        raise ValueError(f'unmapped ISO9660 directory: {name}')
                    walk((*parts, name), start, length, (offset, size))
                else:
                    occupied.append((start, start+length))
                    files.append(Extent(start, length, _component_path((*parts, name))))
        if len(dots) != 2:
            raise ValueError('missing ISO9660 dot directory references')

    walk((), root[1], root[2], root[1:3])
    ordered = sorted(occupied)
    if any(left[1] > right[0] for left, right in zip(ordered, ordered[1:])):
        raise ValueError('overlapping or aliased ISO9660 extents')
    files.sort()
    by_name = {row.path: row for row in files}
    if not {'boot.elf', 'system/SYSTEM.CNF', 'assets/RPK.BIN'} <= by_name.keys():
        raise ValueError('missing required retail ISO9660 members')
    off, size, _ = by_name['system/SYSTEM.CNF']
    if size > MAX_CNF:
        raise ValueError('SYSTEM.CNF exceeds size limit')
    text = read(off, size).decode('utf-8-sig').rstrip('\x00')
    boot = [val.strip() for key, sep, val in (line.partition('=') for line in text.splitlines())
            if sep and key.strip().upper() == 'BOOT2']
    if boot != [BOOT_PROGRAM]:
        raise ValueError('unsupported or ambiguous BOOT2 program')
    off, size, _ = by_name['boot.elf']
    if not 52 <= size <= MAX_ELF:
        raise ValueError('invalid boot ELF length')
    elf = read(off, 52)
    if elf[:7] != b'\x7fELF\x01\x01\x01' or elf[18:20] != b'\x08\x00':
        raise ValueError('boot program is not little-endian MIPS ELF32')

    extents = []
    cursor = gaps = 0
    for row in [*files, Extent(logical, 0, '')]:
        if cursor < row.offset:
            extents.append(Extent(cursor, row.offset-cursor, f'_disc/gap-{gaps}.bin'))
            gaps += 1
        if row.size:
            extents.append(row)
        cursor = row.offset + row.size
    if len(extents) > MAX_ROWS:
        raise ValueError('too many component extents')
    portable_tree((row.path for row in extents), MAX_DEPTH + 2)
    return extents


@contextmanager
def _source(path):
    parent, name = parent_fd(path)
    try:
        with regular_at(parent, name) as stream:
            state = file_stamp(os.fstat(stream.fileno()))
            size = state[2]

            def unchanged():
                if (state != file_stamp(os.fstat(stream.fileno())) or
                        state != file_stamp(os.stat(name, dir_fd=parent, follow_symlinks=False))):
                    raise ValueError('disc source changed during import')

            def bounded(offset, count):
                if not 0 <= offset <= size or not 0 <= count <= min(CHUNK, size-offset):
                    raise ValueError('logical disc read outside bounds')
                stream.seek(offset)
                return read_exact(stream, count)

            yield size, bounded, unchanged
    finally:
        os.close(parent)


def _inventory_row(path, size, sha):
    return {'path': path, 'size': size, 'sha256': sha}


def _identity():
    return {'schema': 2, 'kind': 'at1-native-game-data', 'format': FORMAT, 'sector_bytes': SECTOR,
            'logical_bytes': ISO_BYTES, 'source_sha256': ISO_SHA256, 'boot_program': BOOT_PROGRAM}


def _hash(raw):
    return hashlib.sha256(raw).hexdigest()


def _unique_object(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError('duplicate JSON key in component manifest')
        result[key] = value
    return result


def _read_layout(raw):
    if not raw.endswith(b'\n') or b'\r' in raw or raw.count(b'\n') > MAX_ROWS+2:
        raise ValueError('invalid component layout line framing/limit')
    header, *lines = raw[:-1].decode('ascii').split('\n')
    if header != FORMAT or not lines or lines[0] != f'{ISO_BYTES}\t{ISO_SHA256}':
        raise ValueError('component layout identity differs from the pinned retail file catalog')
    extents, inventory = [], []
    cursor = 0
    names = set()
    for line in lines[1:]:
        cols = line.split('\t')
        if len(cols) != 4:
            raise ValueError('invalid component layout row')
        offset, size, digest, path = cols
        if not _DECIMAL.fullmatch(offset) or not _DECIMAL.fullmatch(size) or not _SHA.fullmatch(digest):
            raise ValueError('invalid component layout extent/digest syntax')
        offset, size = int(offset), int(size)
        if offset != cursor or not 0 < size <= ISO_BYTES - offset:
            raise ValueError('invalid component layout extent coverage')
        cursor += size
        if path.lower() in names:
            raise ValueError('duplicate component layout path')
        names.add(path.lower())
        extents.append(Extent(offset, size, path))
        inventory.append(_inventory_row(path, size, digest))
    if cursor != ISO_BYTES:
        raise ValueError('incomplete component layout extent coverage')
    return extents, inventory


def _verify_roster(root, tree, unused_sources=()):
    problems = []
    remaining = 0

    def report(message):
        nonlocal remaining
        if len(problems) < 8:
            problems.append(message)
        else:
            remaining += 1

    def visit(directory, expected_tree, parent):
        wanted = set(expected_tree)
        wrong_case = set()
        with os.scandir(directory) as entries:
            for entry in entries:
                path = '/'.join((*parent, entry.name))
                kind = entry.stat(follow_symlinks=False).st_mode
                if path in unused_sources and stat.S_ISREG(kind):
                    continue
                if parent == ('assets',) and entry.name == 'loose-resources':
                    if not stat.S_ISDIR(kind):
                        report(f'loose resource adjunct must be a real directory: {path!r}')
                    continue  # separate installed resource inventory
                if not parent and entry.name == 'fonts.at1res':
                    if not stat.S_ISREG(kind):
                        report(f'font adjunct must be a regular file: {path!r}')
                    continue
                key = entry.name.lower()
                expected = expected_tree.get(key)
                if expected is not None and entry.name != expected[0]:
                    correct = '/'.join((*parent, expected[0]))
                    report(f'wrong case for component tree roster member: {path!r}; expected {correct!r}')
                    wrong_case.add(key)
                    continue
                if expected is None or key not in wanted:
                    report(f'unexpected component tree roster member: {path!r}')
                    continue
                wanted.remove(key)
                children = expected[1]
                if children is None:
                    if not stat.S_ISREG(kind):
                        report(f'component payload must be a regular file: {path!r}')
                elif not stat.S_ISDIR(kind):
                    report(f'component path must be a real directory: {path!r}')
                else:
                    fd = os.open(entry.name, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW, dir_fd=directory)
                    try:
                        visit(fd, children, (*parent, entry.name))
                    finally:
                        os.close(fd)
        for key in sorted(wanted - wrong_case):
            path = '/'.join((*parent, expected_tree[key][0]))
            report(f'missing component tree roster member: {path!r}')

    visit(root, tree, ())
    if problems:
        if remaining:
            problems.append(f'... and {remaining} more component tree problems')
        raise ValueError('\n'.join(problems))


def _validate(root):
    stamps = {}

    @contextmanager
    def file(path, expected_size=None):
        try:
            stream = regular_at(root, path)
        except FileNotFoundError as e:
            raise FileNotFoundError(e.errno, e.strerror, path) from e
        except ValueError as e:
            raise ValueError(f'{e}: {path!r}') from e
        with stream:
            now = file_stamp(os.fstat(stream.fileno()))
            if stamps.setdefault(path, now) != now:
                raise ValueError(f'component file changed during validation: {path!r}')
            if expected_size is not None and now[2] != expected_size:
                raise ValueError(f'component file size differs from layout: {path!r} '
                                 f'(bytes: expected {expected_size}, found {now[2]})')
            yield stream, now[2]
            if file_stamp(os.fstat(stream.fileno())) != now:
                raise ValueError(f'component file changed during validation: {path!r}')

    def roster(paths, tree, retired):
        _verify_roster(root, tree, retired)

    result = validate_component_payload(file, roster)
    for path in stamps:
        with file(path):
            pass
    return result


def _validated_program(metadata, boot):
    parts = {}

    def read(path, limit):
        parts[path] = metadata(path, limit)
        return parts[path]

    elf = program_image.restore(read)
    if len(elf) != boot['size'] or _hash(elf) != boot['sha256'] or boot['sha256'] != ELF_SHA256:
        raise ValueError('reconstructed boot ELF differs from the pinned retail file catalog')
    # A reversible but different partition is not an installed native image.
    if parts != program_image.split(elf):
        raise ValueError('noncanonical native program image components')
    return elf, [_inventory_row(path, len(data), _hash(data)) for path, data in parts.items()]


def validate_component_payload(file, verify_roster):
    """Authenticate the retail index, physical files and reconstructed banks."""
    def metadata(path, limit):
        with file(path) as (stream, size):
            if not 0 < size <= limit:
                raise ValueError(f'component {path} size limit exceeded')
            raw = read_exact(stream, size)
        return raw

    raw_layout = metadata(LAYOUT, MAX_INDEX)
    layout, inventory = _read_layout(raw_layout)
    if _hash(raw_layout) != SOURCE_INDEX_SHA256:
        raise ValueError('installed source index differs from the pinned retail file catalog')
    portable_tree([*(row.path for row in layout), MANIFEST, LAYOUT, 'fonts.at1res'], MAX_DEPTH + 2)
    boot = next((rec for rec in inventory if rec['path'] == 'boot.elf'), None)
    if boot is None or boot['size'] > MAX_ELF:
        raise ValueError('missing or oversized boot ELF in layout')
    elf, program_files = _validated_program(metadata, boot)
    # The source index authenticates every named file. A gap can contribute
    # the exact tail of a file's final CDVD sector. Aligned gaps have no reader.
    gaps = {row.path for row in layout if row.path.startswith('_disc/') and not row.offset % SECTOR}
    retired = set(gaps)
    inventory.append(_inventory_row(LAYOUT, len(raw_layout), _hash(raw_layout)))

    stream_extent = next((row for row, rec in zip(layout, inventory)
                          if streams.matches_component(row.path, row.offset, row.size, rec['sha256'])), None)
    rpk_extent = next((row for row, rec in zip(layout, inventory)
                       if rpk.matches_component(row.path, row.offset, row.size, rec['sha256'])), None)
    if stream_extent is None and any(row.path == streams.COMPONENT_PATH for row in layout):
        raise ValueError('unsupported STREAM.AFS layout binding')
    if rpk_extent is None and ELF_SHA256 == rpk.ELF_SHA256:
        raise ValueError('pinned boot ELF requires split RPK.BIN')
    banks = {}
    if rpk_extent is not None:
        retired.add(f'{rpk.PHYSICAL_PATH}/rpk.layout.bin')  # obsolete import sidecar
        banks[rpk_extent] = rpk.PHYSICAL_PATH, rpk.InstalledRpk(elf)
    if stream_extent is not None:
        sidecar = f'{streams.COMPONENT_PATH}/{streams.COMPAT_FILE}'
        bank = streams.InstalledStream(metadata(sidecar, streams.COMPAT_BYTES))
        banks[stream_extent] = streams.COMPONENT_PATH, bank
    virtual_paths = {row.path for row in banks} | {'boot.elf'}
    paths = [r['path'] for r in inventory if r['path'] not in virtual_paths and r['path'] not in gaps]
    paths.extend(r['path'] for r in program_files)
    for row, (prefix, bank) in banks.items():
        if any(other.path.casefold() == prefix.casefold() or other.path.casefold().startswith(prefix.casefold() + '/')
               for other in layout if other != row):
            raise ValueError('split component and logical paths overlap: ' + prefix)
        paths.extend(f'{prefix}/{name}' for name in bank.files)
    paths.append(MANIFEST)
    tree = portable_tree(paths, MAX_DEPTH + 2)
    verify_roster(paths, tree, retired)
    raw_manifest = metadata(MANIFEST, MAX_MANIFEST)
    try:
        manifest = json.loads(raw_manifest.decode('utf-8'), object_pairs_hook=_unique_object)
    except RecursionError as e:
        raise ValueError('component manifest nesting limit exceeded') from e
    fixed = _identity()
    if (not isinstance(manifest, dict) or set(manifest) != {*fixed, 'files'} or
            any(type(manifest[k]) is not type(v) or manifest[k] != v for k, v in fixed.items())):
        raise ValueError('invalid component manifest identity/schema')
    rows = manifest['files']
    if (not isinstance(rows, list) or len(rows) != len(inventory) or
            any(not isinstance(row, dict) or type(row.get('size')) is not int or row != expected
                for row, expected in zip(rows, inventory))):
        raise ValueError('component manifest inventory differs from layout')

    @contextmanager
    def open_child(prefix, name, size):
        path = f'{prefix}/{name}'
        with file(path, size) as (stream, _):
            yield stream

    physical = []
    for row, record in zip(layout, inventory):
        if row.path in gaps:
            continue
        if row.path == 'boot.elf':
            physical.extend(program_files)
            continue
        if row in banks:
            prefix, bank = banks[row]
            receipt = bank.verify(lambda name, n: open_child(prefix, name, n))
            physical.extend(_inventory_row(f'{prefix}/{r["path"]}', r['size'], r['sha256']) for r in receipt['files'])
            continue
        physical.append(record)
        digest = hashlib.sha256()
        with file(row.path, row.size) as (stream, _):
            for cursor in range(0, row.size, CHUNK):
                data = read_exact(stream, min(CHUNK, row.size-cursor))
                digest.update(data)
        actual = digest.hexdigest()
        if actual != record['sha256']:
            raise ValueError(f'component SHA-256 differs from index: {row.path}')
    verify_roster(paths, tree, retired)
    physical.extend(inventory[len(layout):])
    physical.append(_inventory_row(MANIFEST, len(raw_manifest), _hash(raw_manifest)))
    return {'schema': 2, 'logical_bytes': ISO_BYTES, 'elf_sha256': boot['sha256'], 'files': physical}


def validate_component_data_dir(root: Path) -> dict:
    """Verify the complete installed component directory."""
    fd = directory_fd(root)
    try:
        start = file_stamp(os.fstat(fd))
        result = _validate(fd)
        check = directory_fd(root)
        try:
            if file_stamp(os.fstat(check)) != start:
                raise ValueError('component directory changed during validation')
        finally:
            os.close(check)
        return result
    finally:
        os.close(fd)


def _write_components(stage, extents, read):
    lines = [FORMAT, f'{ISO_BYTES}\t{ISO_SHA256}']
    inventory = []
    logical_hash = hashlib.sha256()
    # The RPK directory also comes from this program, independent of disc order.
    boot = next(extent for extent in extents if extent.path == 'boot.elf')
    elf = b''.join(read(boot.offset + at, min(CHUNK, boot.size - at)) for at in range(0, boot.size, CHUNK))
    if _hash(elf) != ELF_SHA256:
        raise ValueError('unsupported/prototype actual boot ELF')
    for row in extents:
        def read_member(offset, count):
            return read(row.offset + offset, count)
        if row == boot:
            logical_hash.update(elf)
            sha = ELF_SHA256
            for name, data in program_image.split(elf).items():
                write_new(stage, name, data)
        elif row.path.startswith('_disc/') and not row.offset % SECTOR:
            digest = hashlib.sha256()
            for cursor in range(0, row.size, CHUNK):
                data = read_member(cursor, min(CHUNK, row.size - cursor))
                digest.update(data)
                logical_hash.update(data)
            sha = digest.hexdigest()
        elif (row.path, row.offset, row.size) == (rpk.COMPONENT_PATH, rpk.COMPONENT_OFFSET, rpk.ARCHIVE_BYTES):
            if boot.size != rpk.ELF_BYTES:
                raise ValueError('unsupported RPK boot ELF size')
            def emit(name):
                return synced_output(stage, f'{rpk.PHYSICAL_PATH}/{name}')
            rpk.plan_original(read_member, elf, emit, logical_hash)
            sha = rpk.ARCHIVE_SHA256
        elif (row.path, row.offset, row.size) == (streams.COMPONENT_PATH, streams.COMPONENT_OFFSET, streams.ARCHIVE_BYTES):
            streams.unpack(read_member, lambda name: new_file_at(stage, f'{row.path}/{name}'), logical_hash)
            sha = streams.ARCHIVE_SHA256
        else:
            digest = hashlib.sha256()
            with synced_output(stage, row.path) as stream:
                for cursor in range(0, row.size, CHUNK):
                    data = read_member(cursor, min(CHUNK, row.size-cursor))
                    digest.update(data)
                    logical_hash.update(data)
                    stream.write(data)
            sha = digest.hexdigest()
        inventory.append(_inventory_row(row.path, row.size, sha))
        lines.append(f'{row.offset}\t{row.size}\t{sha}\t{row.path}')
    if logical_hash.hexdigest() != ISO_SHA256:
        raise ValueError('full logical SHA-256 differs from pinned retail disc')
    raw = ('\n'.join(lines) + '\n').encode('ascii')
    if len(raw) > MAX_INDEX:
        raise ValueError('component layout size limit exceeded')
    write_new(stage, LAYOUT, raw)
    inventory.append(_inventory_row(LAYOUT, len(raw), _hash(raw)))
    manifest = json.dumps({**_identity(), 'files': inventory}, indent=2) + '\n'
    write_new(stage, MANIFEST, manifest.encode('utf-8'))


def build_component_data(source: Path, destination: Path) -> dict:
    """Stage in the existing output parent; validate and atomically publish once."""
    parent, name = parent_fd(destination)
    try:
        try:
            os.stat(name, dir_fd=parent, follow_symlinks=False)
        except FileNotFoundError:
            pass
        else:
            raise ValueError('destination exists; refusing overwrite')
        with _source(source) as (size, read, unchanged):
            plan = _disc_plan(read, size)
            usage = os.fstatvfs(parent)
            if usage.f_bavail * usage.f_frsize < size + MAX_MANIFEST + MAX_INDEX + len(plan) * usage.f_frsize:
                raise ValueError('insufficient free space for component data')
            with staged_directory(parent, name, '.at1-components-') as stage:
                _write_components(stage, plan, read)
                result = _validate(stage)
                sync_directory(stage, recursive=True)
                unchanged()
        return result
    finally:
        os.close(parent)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    choice = parser.add_mutually_exclusive_group(required=True)
    choice.add_argument('--source', type=Path, help='pinned retail ISO')
    choice.add_argument('--validate', type=Path, help='verify an existing component directory offline')
    parser.add_argument('--destination', type=Path, help='new component directory in an existing parent')
    args = parser.parse_args()
    if (args.source is None) != (args.destination is None):
        parser.error('--destination is required with --source and forbidden with --validate')
    try:
        result = (validate_component_data_dir(args.validate) if args.validate is not None
                  else build_component_data(args.source, args.destination))
    except (OSError, ValueError) as e:
        if args.validate is not None:
            parser.exit(1, f'Cannot validate {str(args.validate)!r}:\n{e}\n'
                           'Check that you selected the game-data directory. For an incomplete or damaged install, '
                           're-extract the full PLAYER archive or import your SLPS-25604 disc into a new directory. '
                           'Do not mix files from different installations. No files were changed.\n')
        parser.exit(1, f'{e}\n')
    print(json.dumps(result, indent=2))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
