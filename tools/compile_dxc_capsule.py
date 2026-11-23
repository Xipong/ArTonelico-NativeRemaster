#!/usr/bin/env python3
"""Pack independently reproduced DXC outputs; emit a bounded immutable C++ table.

Private build input only. The build must provide a trusted pack SHA-256, not a
hash obtained from the pack itself. No runtime loading of user-written DXIL.
"""
from __future__ import annotations

import argparse
import hashlib
import io
import json
import os
from pathlib import Path
import re
import struct
import subprocess
from zipfile import ZIP_STORED, ZipFile, ZipInfo

FORMAT = 'at1-dxil-startup-v1'
HEX = re.compile(r'[0-9a-f]{64}')
MAX_BLOB = 2 << 20
MAX_PACK = 16 << 20
MAX_COUNT = 128
PLAYER_INPUTS = {'compiler_sha256': 'dxcompiler.dll', 'validator_sha256': 'dxil.dll',
                 'runner_sha256': 'ArTonelico.exe', 'source_binding_sha256': 'source-binding.json'}


def digest(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def hash_file(path: Path) -> str:
    with path.open('rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def check_blob(data: bytes) -> None:
    if not 32 <= len(data) <= MAX_BLOB or data[:4] != b'DXBC' or struct.unpack_from('<I', data, 24)[0] != len(data):
        raise ValueError('invalid DXIL container')
    count, = struct.unpack_from('<I', data, 28)
    if not count or 32 + 4 * count > len(data):
        raise ValueError('invalid DXIL part table')
    present = False
    for (off,) in struct.iter_unpack('<I', data[32:32 + 4 * count]):
        if off < 32 + 4 * count or off + 8 > len(data):
            raise ValueError('invalid DXIL part offset')
        kind, size = struct.unpack_from('<4sI', data, off)
        if off + 8 + size > len(data):
            raise ValueError('invalid DXIL part size')
        present |= kind == b'DXIL' and size > 0
    if not present:
        raise ValueError('DXIL bitcode part is missing')


def seeds(root: Path) -> dict[str, bytes]:
    result = {}
    total = 0
    for p in sorted(root.iterdir()):
        if not p.is_file() or p.is_symlink() or p.suffix != '.dxil' or not HEX.fullmatch(p.stem):
            raise ValueError(f'unexpected seed input: {p.name}')
        size = p.stat().st_size
        total += size
        if not 64 <= size <= MAX_BLOB + 32 or len(result) == MAX_COUNT or total > MAX_PACK:
            raise ValueError('seed extent exceeds budget')
        content = p.read_bytes()
        stamp, data = content[:32], content[32:]
        if digest(data) != stamp.hex():
            raise ValueError(f'DXC witness digest mismatch: {p.name}')
        check_blob(data)
        result[p.stem] = data
    if not result:
        raise ValueError('empty seed archive')
    return result


def pack(first: Path, second: Path, player: Path, output: Path) -> str:
    blobs = seeds(first)
    if blobs != seeds(second):
        raise ValueError('independent DXC passes produced different keys or bytecode')
    manifest = {'format': FORMAT, 'entries': {k: digest(v) for k, v in blobs.items()},
                **{k: hash_file(player / name) for k, name in PLAYER_INPUTS.items()}}
    with ZipFile(output, 'x', compression=ZIP_STORED) as z:
        z.writestr(ZipInfo('manifest.json'), json.dumps(manifest, sort_keys=True, separators=(',', ':')))
        for key, data in blobs.items():
            z.writestr(ZipInfo(f'{key}.dxil'), data)
    return hash_file(output)


def decode(path: Path, expected: str) -> tuple[dict, dict[str, bytes]]:
    if not HEX.fullmatch(expected):
        raise ValueError('invalid pack digest')
    with path.open('rb') as f:
        raw = f.read(MAX_PACK + 1)
    if len(raw) > MAX_PACK:
        raise ValueError('invalid pack digest or extent')
    if digest(raw) != expected:
        raise ValueError('untrusted DXIL pack')
    with ZipFile(io.BytesIO(raw)) as z:
        listing = z.infolist()
        if not 2 <= len(listing) <= MAX_COUNT + 1 or sum(i.file_size for i in listing) > MAX_PACK:
            raise ValueError('archive exceeded budget')
        if any(i.compress_type != ZIP_STORED or i.file_size > MAX_BLOB for i in listing):
            raise ValueError('invalid archive member extent/type')
        manifest = json.loads(z.read('manifest.json'))
        if manifest.get('format') != FORMAT or not all(HEX.fullmatch(manifest[k]) for k in PLAYER_INPUTS):
            raise ValueError('invalid pack identity')
        if not isinstance(manifest['entries'], dict) or not manifest['entries']:
            raise ValueError('invalid entry manifest')
        result = {}
        for k, sha in sorted(manifest['entries'].items()):
            if not HEX.fullmatch(k) or not HEX.fullmatch(sha):
                raise ValueError('invalid hash in entry manifest')
            data = z.read(f'{k}.dxil')
            if digest(data) != sha:
                raise ValueError('unexpected DXIL binary')
            check_blob(data)
            result[k] = data
        expected_names = ['manifest.json', *(f'{k}.dxil' for k in result)]
        if sorted(z.namelist()) != sorted(expected_names):
            raise ValueError('unexpected archive member names')
        return manifest, result


def header(pack_path: Path, expected: str, output: Path) -> None:
    manifest, entries = decode(pack_path, expected)
    write_header(manifest, entries, output)


def write_header(manifest: dict, entries: dict[str, bytes], output: Path) -> None:
    def sequence(data):
        return ','.join(f'0x{v:02x}' for v in data)
    with output.open('x', encoding='ascii', newline='\n') as f:
        f.write('#pragma once\n#include "at1_dxc_precompiled.hpp"\nnamespace at1::dxc_precompiled {\n')
        for field, key in [('kCompilerSha256', 'compiler_sha256'), ('kValidatorSha256', 'validator_sha256')]:
            f.write(f'inline constexpr Digest {field}={{{sequence(bytes.fromhex(manifest[key]))}}};\n')
        for i, data in enumerate(entries.values()):
            f.write(f'inline constexpr std::uint8_t blob{i}[]={{\n')
            for off in range(0, len(data), 24):
                f.write(sequence(data[off:off + 24]) + ',\n')
            f.write('};\n')
        f.write(f'inline constexpr std::array<Entry,{len(entries)}> kBytecodes{{{{\n')
        for i, (k, data) in enumerate(entries.items()):
            value = sequence(bytes.fromhex(digest(data)))
            f.write(f'  {{{{{sequence(bytes.fromhex(k))}}}, std::span<const std::uint8_t>{{blob{i}}}, {{{value}}}}},\n')
        f.write('}};\n} // namespace at1::dxc_precompiled\n')


def verify_player(manifest: dict, player: Path) -> None:
    for key, filename in PLAYER_INPUTS.items():
        if hash_file(player / filename) != manifest[key]:
            raise ValueError(f'DXIL inputs do not match the qualified PLAYER: {filename}')


def build(pack_path: Path, expected: str, player: Path, cxx: Path, work: Path, output: Path) -> None:
    """Build the named helper without writing into the binary or SDK tree."""
    manifest, entries = decode(pack_path, expected)
    verify_player(manifest, player)
    if output.name != 'at1-dxc-precompiled.dll' or output.exists() or output.is_symlink():
        raise ValueError('a fresh at1-dxc-precompiled.dll destination is required')
    work.mkdir()
    write_header(manifest, entries, work / 'at1_dxc_precompiled_data.hpp')
    native = Path(__file__).resolve().parents[1] / 'native'
    def win(path):
        return subprocess.check_output(['wslpath', '-m', str(path.resolve())], text=True).strip()
    binary = work / output.name
    cxx = cxx.resolve(strict=True)
    env = {**os.environ, 'PATH': str(cxx.parent) + os.pathsep + os.environ.get('PATH', '')}
    subprocess.run([str(cxx), '-shared', '-static', '-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror',
                    '-I' + win(work), '-I' + win(native), win(native / 'at1_dxc_precompiled.cpp'),
                    '-lbcrypt', '-o', win(binary)], env=env, check=True)
    with binary.open('rb') as src:
        if src.read(2) != b'MZ':
            raise ValueError('native compiler did not emit a Windows DLL')
        src.seek(0)
        with output.open('xb') as dest:
            while data := src.read(256 << 10):
                dest.write(data)
    print(hash_file(output))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest='verb', required=True)
    p = sub.add_parser('pack')
    for a in ('first', 'second', 'player', 'output'):
        p.add_argument(a, type=Path)
    p = sub.add_parser('header')
    p.add_argument('pack', type=Path)
    p.add_argument('expected_sha256')
    p.add_argument('output', type=Path)
    p = sub.add_parser('build')
    p.add_argument('pack', type=Path)
    p.add_argument('expected_sha256')
    for a in ('player', 'cxx', 'work', 'output'):
        p.add_argument(a, type=Path)
    a = parser.parse_args()
    if a.verb == 'pack':
        print(pack(a.first, a.second, a.player, a.output))
    elif a.verb == 'header':
        header(a.pack, a.expected_sha256, a.output)
    else:
        build(a.pack, a.expected_sha256, a.player, a.cxx, a.work, a.output)


if __name__ == '__main__':
    main()
