"""Lossless installed SLPS image. Offsets below are FILE coordinates, not EE VAs.

The original disc index still describes the logical program. Only the complement
of the named banks resides in memory.at1data; no second boot file or database
copy is needed. The tables use their native fixed-width little-endian records.
"""
import argparse
import hashlib
import os
from pathlib import Path
import stat
import struct

MEMORY = 'system/memory.at1data'
_SIZE = 9_974_324
_MAGIC = b'AT1MEM01'
_HEADER = struct.Struct('<8sII')
_EXTENT = struct.Struct('<III')
_LIMIT = 64 << 20

# Stable bank numbers. Multiple extents in one bank concatenate in source order.
# Retain alignment, terminators, and the original aliases within string pools.
_BANKS = {
    'system/resources.at1index': ((0x2e7d88, 2805 * 12), (0x7fd408, 67894)),
    'system/disc.at1meta': ((0, 0x1000), (0x97b6b8, _SIZE - 0x97b6b8)),
    'fonts/retail.at1font': ((0x545ef0, 4558), (0x5470c0, 2279 * 288)),
    'database/skills.at1db': ((0x5e74a0, 309 * 24),),
    'database/enemies.at1db': ((0x5f3620, 171 * 64),),
    'database/crystals.at1db': ((0x6066c8, 340 * 68),),
    'database/songs.at1db': ((0x60c118, 105 * 144),),
    'database/items.at1db': ((0x610088, 72 * 64), (0x611288, 35 * 108),
                             (0x612150, 29 * 108), (0x612d90, 20 * 112),
                             (0x613650, 24 * 44), (0x613a70, 34 * 32), (0x613eb0, 12 * 20),
                             (0x797e40, 13 * 2), (0x797e60, 12 * 2), (0x797e78, 12 * 4)),
    'database/cards.at1db': ((0x5ebb18, 108 * 16), (0x5ec1d8, 124 * 24),
                             (0x5ecd78, 28 * 52), (0x5ed328, 99 * 16)),
    'database/recipes.at1db': ((0x613fa0, 109 * 24),),  # 108 recipes and the -1 sentinel
    # Retail UI pools, not a selection derived from any particular translation.
    # The event scripts live independently under assets/rpk/Event/.
    'localization/ja/ui.at1strings': tuple((start, end-start) for start, end in (
        (0x84e298, 0x84e7c0), (0x8a1e00, 0x8b2528), (0x8b2ca0, 0x8b2d38),
        (0x8b3220, 0x8b3240), (0x8b41f8, 0x8bd6a8), (0x8bee70, 0x8c6e80),
        (0x8c7f30, 0x8c9588), (0x8d44e8, 0x902e00), (0x90c260, 0x90c350),
        (0x9115d8, 0x911620), (0x911ac0, 0x912730), (0x912c18, 0x91d010),
        (0x924498, 0x9244d0), (0x92a3e0, 0x93a8c0), (0x93bcf8, 0x93cdc0),
        (0x93d380, 0x93dad8), (0x93ed68, 0x940650), (0x941860, 0x960f48),
        (0x9616b8, 0x9622f0), (0x979448, 0x9796d0), (0x979dd8, 0x979de0),
        (0x97a428, 0x97ab30))),
}
PATHS = (MEMORY, *_BANKS)


def _layout(size):
    if not 0 < size <= _LIMIT:
        raise ValueError('invalid program image size')
    # Only SLPS-25604 has a known decomposition. Small stand-alone component
    # fixtures have no known tables. Source identity is checked by the owner.
    banks = _BANKS if size == _SIZE else {}
    entries = sorted((offset, length, i) for i, spans in enumerate(banks.values(), 1)
                     for offset, length in spans)
    header = bytearray(_HEADER.pack(_MAGIC, size, len(entries)))
    cursor = 0
    for offset, length, i in entries:
        if offset < cursor or length <= 0 or offset + length > size:
            raise ValueError('overlapping or invalid program bank')
        header.extend(_EXTENT.pack(i, offset, length))
        cursor = offset + length
    return bytes(header), entries


def split(elf: bytes) -> dict[str, bytes]:
    header, entries = _layout(len(elf))
    parts = {MEMORY: bytearray(header)}
    cursor = 0
    for offset, length, i in entries:
        parts[MEMORY].extend(elf[cursor:offset])
        cursor = offset + length
        parts.setdefault(PATHS[i], bytearray()).extend(elf[offset:cursor])
    parts[MEMORY].extend(elf[cursor:])
    return {path: bytes(data) for path, data in parts.items()}


def restore(read) -> bytes:
    """Read bounded banks via the caller's filesystem/ZIP capabilities.

    This checks the partition, not the identity of the assembled source.
    """
    memory = read(MEMORY, _LIMIT + _HEADER.size)
    if len(memory) < _HEADER.size:
        raise ValueError('truncated program image')
    _, size, _ = _HEADER.unpack_from(memory)
    header, entries = _layout(size)
    if not memory.startswith(header) or len(memory) != len(header) + size - sum(n for _, n, _ in entries):
        raise ValueError('program image layout or size mismatch')
    program = bytearray(size)
    cursor, at = 0, len(header)
    for offset, length, _ in entries:
        end = at + offset - cursor
        program[cursor:offset] = memory[at:end]
        at, cursor = end, offset + length
    program[cursor:] = memory[at:]
    if entries:
        for path, spans in _BANKS.items():
            bound = sum(n for _, n in spans)
            payload = read(path, bound)
            if len(payload) != bound:
                raise ValueError(f'wrong program bank size: {path}')
            at = 0
            for offset, length in spans:
                program[offset:offset+length] = payload[at:at+length]
                at += length
    return bytes(program)


def _checked(path):
    attr = path.lstat()
    if stat.S_ISLNK(attr.st_mode) or getattr(attr, 'st_file_attributes', 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT:
        raise ValueError(f'unsafe program component: {path}')
    return attr


def _read(root, name, limit):
    path = root / name
    for parent in path.parents:
        _checked(parent)
    attr = _checked(path)
    if not stat.S_ISREG(attr.st_mode) or attr.st_size > limit:
        raise ValueError(f'invalid program component: {path}')
    with path.open('rb') as stream:
        return stream.read(limit+1)


def read_directory(root: Path) -> bytes:
    """Read a local tool input. Secure import and archive verification supply their own reader."""
    from at1_iso_root import ELF_SHA256

    elf = restore(lambda name, limit: _read(Path(root).absolute(), name, limit))
    if hashlib.sha256(elf).hexdigest() != ELF_SHA256:
        raise ValueError('installed program does not match the Japanese retail source')
    return elf


def migrate(root: Path):
    """Upgrade a closed local installation. Never overwrite an existing bank."""
    from at1_iso_root import ELF_SHA256, SOURCE_INDEX_SHA256

    root = root.absolute()
    if hashlib.sha256(_read(root, 'disc.at1layout', 1 << 20)).hexdigest() != SOURCE_INDEX_SHA256:
        raise ValueError('not an installed SLPS-25604 component directory')
    try:
        source = _read(root, 'boot.elf', _SIZE)
    except FileNotFoundError:
        read_directory(root)
        return
    if hashlib.sha256(source).hexdigest() != ELF_SHA256:
        raise ValueError('unsupported or modified boot.elf; installation not changed')
    parts = split(source)
    missing = []
    # Accept an interrupted migration only if every existing part is exact.
    for name in (*PATHS[1:], MEMORY):
        try:
            if _read(root, name, len(parts[name])) != parts[name]:
                raise ValueError(f'conflicting program component: {name}')
        except FileNotFoundError:
            missing.append(name)
    for name in missing:
        path = root
        for directory in Path(name).parts[:-1]:
            path /= directory
            path.mkdir(exist_ok=True)
            _checked(path)
        target = root / name
        with target.open('xb') as output:
            output.write(parts[name])
            output.flush()
            os.fsync(output.fileno())
    if read_directory(root) != source or _read(root, 'boot.elf', _SIZE) != source:
        raise ValueError('program image changed during migration; original retained')
    (root / 'boot.elf').unlink()


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description='Upgrade the installed program only. Close the game first.')
    parser.add_argument('--migrate', required=True, type=Path, metavar='GAME_DATA')
    args = parser.parse_args()
    try:
        migrate(args.migrate)
    except (OSError, ValueError) as error:
        parser.exit(1, f'{error}\n')
    print(f'Verified SLPS-25604 native program: {len(PATHS)} components')
