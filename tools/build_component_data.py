#!/usr/bin/env python3
"""Split the pinned retail ISO/AT1PAK01 into PC components and verify offline.

Linux/WSL, standard library only. The source is opened read-only; the complete
logical disc is preserved as named files plus exact gap bytes, not a shadow ISO.
"""
from __future__ import annotations

import argparse
from bisect import bisect_right
from contextlib import contextmanager, closing, ExitStack
import hashlib
import json
import os
from pathlib import Path
import re
import secrets
import shutil
import stat
from typing import Callable, NamedTuple, cast

from asset_filesystem import directory_fd, parent_fd, regular_at, rename_new, sync_directory, write_new
from at1_pak import MAGIC as PAK_MAGIC, MAX_LOGICAL, SECTOR, PakReader, read_exact
from build_game_data import BOOT_PROGRAM, ELF_SHA256, ISO_BYTES, ISO_SHA256
import install_rpk_assets as rpk
import install_stream_audio as streams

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
_SEGMENT = re.compile(r'[A-Za-z0-9_][A-Za-z0-9_.-]*\Z', re.ASCII)
_DEVICE = re.compile(r'(?:CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])\Z')
_SHA = re.compile(r'[0-9a-f]{64}\Z')
_DECIMAL = re.compile(r'(?:0|[1-9][0-9]{0,10})\Z')


class Extent(NamedTuple):
    offset: int
    size: int
    path: str


def _portable_name(name):
    return (0 < len(name) <= 255 and _SEGMENT.fullmatch(name) and not name.endswith('.')
            and not _DEVICE.fullmatch(name.split('.')[0].upper()))


def _portable_path(path):
    parts = path.split('/', MAX_DEPTH + 2)
    return len(parts) <= MAX_DEPTH + 2 and all(_portable_name(name) for name in parts)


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
    if logical != ISO_BYTES or not 18 * SECTOR <= logical <= MAX_LOGICAL or logical % SECTOR:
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
                if not _portable_name(name) or folded in names:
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
    _tree(row.path for row in extents)
    return extents


def _tree(paths):
    """Expected directory trie, refusing Windows aliases at every depth."""
    root = {}
    for path in paths:
        if not _portable_path(path):
            raise ValueError('unsafe component path')
        node = root
        parts = path.split('/')
        for i, part in enumerate(parts):
            key = part.lower()
            leaf = i == len(parts) - 1
            if key not in node:
                node[key] = (part, None if leaf else {})
            elif leaf or node[key][0] != part or node[key][1] is None:
                raise ValueError('case-colliding or aliasing component path')
            if not leaf:
                node = node[key][1]
    return root


def _stamp(st):
    return (st.st_dev, st.st_ino, st.st_size, st.st_mtime_ns, st.st_ctime_ns)


class _OpenedPak:
    """Adapt a no-follow descriptor to PakReader without reopening by pathname."""
    def __init__(self, stream):
        self.stream = stream

    def open(self, mode):
        return os.fdopen(os.dup(self.stream.fileno()), mode)


@contextmanager
def _source(path):
    parent, name = parent_fd(path)
    try:
        with regular_at(parent, name) as stream, ExitStack() as stack:
            state = _stamp(os.fstat(stream.fileno()))
            size = state[2]

            def unchanged():
                if (state != _stamp(os.fstat(stream.fileno())) or
                        state != _stamp(os.stat(name, dir_fd=parent, follow_symlinks=False))):
                    raise ValueError('disc source changed during import')

            # Sniff without moving the underlying offset of the descriptor
            # later duplicated by PakReader. A buffered read can read ahead.
            magic = os.pread(stream.fileno(), len(PAK_MAGIC), 0)
            read: Callable[[int, int], bytes]
            if magic == PAK_MAGIC or Path(path).suffix.lower() == '.at1pak':
                # PakReader needs only Path.open('rb'), which the adapter supplies.
                pak = stack.enter_context(closing(PakReader(cast(Path, _OpenedPak(stream)))))
                if pak.source_sha256 != ISO_SHA256 or pak.logical_bytes != ISO_BYTES:
                    raise ValueError('AT1PAK01 header does not identify the pinned retail disc')
                size = pak.logical_bytes
                read = pak.read
            else:
                def read_iso(offset, count):
                    stream.seek(offset)
                    return read_exact(stream, count)
                read = read_iso

            def bounded(offset, count):
                if not 0 <= offset <= size or not 0 <= count <= min(CHUNK, size-offset):
                    raise ValueError('logical disc read outside bounds')
                return read(offset, count)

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
        raise ValueError('invalid component layout retail identity')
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


def _verify_roster(root, tree):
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
                if parent == ('assets',) and entry.name == 'loose-resources':
                    if not stat.S_ISDIR(kind):
                        report(f'loose resource adjunct must be a real directory: {path!r}')
                    continue  # separate installed resource inventory
                if not parent and entry.name in ('fonts.at1res', 'fonts.at1res.d'):
                    # Do not traverse or accept a symlink for either adjunct.
                    if not (stat.S_ISDIR(kind) or (entry.name == 'fonts.at1res' and stat.S_ISREG(kind))):
                        report(f'font adjunct must be a regular file or real directory as named: {path!r}')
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


def _validate(root, plan_stream=False, plan_rpk=False):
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
            now = _stamp(os.fstat(stream.fileno()))
            if stamps.setdefault(path, now) != now:
                raise ValueError(f'component file changed during validation: {path!r}')
            if expected_size is not None and now[2] != expected_size:
                raise ValueError(f'component file size differs from layout: {path!r} '
                                 f'(bytes: expected {expected_size}, found {now[2]})')
            yield stream, now[2]
            if _stamp(os.fstat(stream.fileno())) != now:
                raise ValueError(f'component file changed during validation: {path!r}')

    def metadata(path, limit):
        with file(path) as (stream, size):
            if not 0 < size <= limit:
                raise ValueError(f'component {path} size limit exceeded')
            raw = read_exact(stream, size)
        return raw

    raw_layout = metadata(LAYOUT, MAX_INDEX)
    layout, inventory = _read_layout(raw_layout)
    inventory.append(_inventory_row(LAYOUT, len(raw_layout), _hash(raw_layout)))
    stream_extent = next((row for row, rec in zip(layout, inventory)
                          if streams.matches_component(row.path, row.offset, row.size, rec['sha256'])), None)
    rpk_extent = next((row for row, rec in zip(layout, inventory)
                       if rpk.matches_component(row.path, row.offset, row.size, rec['sha256'])), None)
    banks = {}
    stream_path = streams.COMPONENT_PATH
    if stream_extent:
        try:
            stream_info = os.stat(stream_path, dir_fd=root, follow_symlinks=False)
        except (FileNotFoundError, NotADirectoryError):
            pass  # Let the tree check describe the missing or invalid path.
        else:
            if stat.S_ISDIR(stream_info.st_mode):
                banks[stream_extent] = (stream_path, streams.InstalledStream(
                    metadata(f'{stream_path}/{streams.COMPAT_FILE}', streams.COMPAT_BYTES)))
    rpk_path = rpk.PHYSICAL_PATH
    if rpk_extent:
        try:
            split = os.stat(rpk_path, dir_fd=root, follow_symlinks=False)
        except FileNotFoundError:
            pass
        else:
            if not stat.S_ISDIR(split.st_mode):
                raise ValueError('split RPK must be a real directory')
            boot_sha = next((rec['sha256'] for rec in inventory if rec['path'] == 'boot.elf'), None)
            if boot_sha != rpk.ELF_SHA256:
                raise ValueError('split RPK boot ELF binding mismatch')
            banks[rpk_extent] = (rpk_path, rpk.InstalledRpk(
                metadata(f'{rpk_path}/{rpk.COMPAT_FILE}', rpk.COMPAT_BYTES)))
    virtual_paths = {row.path for row in banks}
    paths = [r['path'] for r in inventory if r['path'] not in virtual_paths]
    for prefix, bank in banks.values():
        paths.extend(f'{prefix}/{name}' for name in bank.files)
    tree = _tree([*paths, MANIFEST])
    _verify_roster(root, tree)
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

    starts = [row.offset for row in layout]

    @contextmanager
    def open_child(prefix, name, size):
        with file(f'{prefix}/{name}', size) as (stream, _):
            yield stream

    def read(offset, count):
        if not 0 <= offset <= ISO_BYTES or not 0 <= count <= min(CHUNK, ISO_BYTES-offset):
            raise ValueError('component logical read outside bounds')
        result = bytearray()
        i = bisect_right(starts, offset) - 1
        while count:
            row = layout[i]
            size = min(count, row.offset+row.size-offset)
            if row in banks:
                prefix, bank = banks[row]
                result.extend(bank.read(offset - row.offset, size, lambda name, n: open_child(prefix, name, n)))
            else:
                with file(row.path, row.size) as (stream, _):
                    stream.seek(offset-row.offset)
                    result.extend(read_exact(stream, size))
            offset += size
            count -= size
            i += 1
        return bytes(result)

    # A self-consistent index and manifest alone must not be able to rename,
    # merge or split the canonical mapping of the exact same logical bytes.
    if _disc_plan(read, ISO_BYTES) != layout:
        raise ValueError('component layout is not the canonical ISO9660 projection')
    logical_hash = hashlib.sha256()
    physical = []
    plans = {}
    for row, record in zip(layout, inventory):
        if row in banks:
            prefix, bank = banks[row]
            receipt = bank.verify(lambda name, n: open_child(prefix, name, n), logical_hash)
            physical.extend(_inventory_row(f'{prefix}/{r["path"]}', r['size'], r['sha256']) for r in receipt['files'])
            continue
        physical.append(record)
        if plan_stream and row == stream_extent:
            with file(row.path, row.size) as (stream, _):
                plans['stream_plan'] = streams.scan_original(stream, logical_hash=logical_hash)
            continue  # scan_original independently requires the pinned AFS SHA-256
        if plan_rpk and row == rpk_extent:
            with file(row.path, row.size) as (stream, _):
                plans['rpk_plan'] = rpk.scan_original(stream, metadata('boot.elf', rpk.ELF_BYTES), logical_hash=logical_hash)
            continue  # scan_original independently requires the pinned RPK and ELF SHA-256s
        digest = hashlib.sha256()
        with file(row.path, row.size) as (stream, _):
            for cursor in range(0, row.size, CHUNK):
                data = read_exact(stream, min(CHUNK, row.size-cursor))
                digest.update(data)
                logical_hash.update(data)
        actual = digest.hexdigest()
        if actual != record['sha256']:
            raise ValueError(f'component SHA-256 differs from index: {row.path}')
        if row.path == 'boot.elf' and actual != ELF_SHA256:
            raise ValueError('unsupported/prototype actual boot ELF')
    if logical_hash.hexdigest() != ISO_SHA256:
        raise ValueError('full logical SHA-256 differs from pinned retail disc')
    _verify_roster(root, tree)
    for path in stamps:
        with file(path):
            pass
    physical.extend((inventory[-1], _inventory_row(MANIFEST, len(raw_manifest), _hash(raw_manifest))))
    return {'schema': 2, 'logical_bytes': ISO_BYTES, 'files': physical, **plans}


def validate_component_data_dir(root: Path, *, plan_stream=False, plan_rpk=False) -> dict:
    """Check the exact tree, ISO projection and every byte without the source disc."""
    fd = directory_fd(root)
    try:
        start = _stamp(os.fstat(fd))
        result = _validate(fd, plan_stream, plan_rpk)
        check = directory_fd(root)
        try:
            if _stamp(os.fstat(check)) != start:
                raise ValueError('component directory changed during validation')
        finally:
            os.close(check)
        return result
    finally:
        os.close(fd)


def _new_extent(root, path):
    parts = path.split('/')
    fd = os.dup(root)
    try:
        for part in parts[:-1]:
            try:
                os.mkdir(part, 0o700, dir_fd=fd)
            except FileExistsError:
                pass
            sub = os.open(part, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW, dir_fd=fd)
            os.close(fd)
            fd = sub
        return os.fdopen(os.open(parts[-1], os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW,
                               0o600, dir_fd=fd), 'wb')
    finally:
        os.close(fd)


def _write_components(stage, extents, read):
    lines = [FORMAT, f'{ISO_BYTES}\t{ISO_SHA256}']
    inventory = []
    logical_hash = hashlib.sha256()
    for row in extents:
        digest = hashlib.sha256()
        with _new_extent(stage, row.path) as stream:
            for cursor in range(0, row.size, CHUNK):
                data = read(row.offset+cursor, min(CHUNK, row.size-cursor))
                digest.update(data)
                logical_hash.update(data)
                stream.write(data)
            stream.flush()
            os.fsync(stream.fileno())
        sha = digest.hexdigest()
        if row.path == 'boot.elf' and sha != ELF_SHA256:
            raise ValueError('unsupported/prototype actual boot ELF')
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
            stage = '.at1-components-' + secrets.token_hex(12)
            os.mkdir(stage, 0o700, dir_fd=parent)
            published = False
            try:
                fd = os.open(stage, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW, dir_fd=parent)
                try:
                    _write_components(fd, plan, read)
                    result = _validate(fd)
                    sync_directory(fd, recursive=True)
                    unchanged()
                    if _stamp(os.fstat(fd)) != _stamp(os.stat(stage, dir_fd=parent, follow_symlinks=False)):
                        raise ValueError('staging directory changed before publication')
                    rename_new(parent, stage, name)
                    published = True
                    sync_directory(parent)
                finally:
                    os.close(fd)
            finally:
                if not published:
                    shutil.rmtree(stage, dir_fd=parent)
        return result
    finally:
        os.close(parent)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    choice = parser.add_mutually_exclusive_group(required=True)
    choice.add_argument('--source', type=Path, help='pinned retail ISO or AT1PAK01')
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
