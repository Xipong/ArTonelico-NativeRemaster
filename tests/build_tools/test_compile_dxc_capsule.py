"""The private DXIL compiler input must be reproduced and independently pinned."""
import hashlib
import os
import shlex
import shutil
import subprocess
import sys
from pathlib import Path
import struct
from zipfile import ZipFile

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
from compile_dxc_capsule import decode, header, pack, verify_player


def witness(byte: int) -> bytes:
    blob = struct.pack('<4s16sIIII4sI', b'DXBC', b'\0' * 16, 1, 45, 1, 36, b'DXIL', 1) + bytes([byte])
    return hashlib.sha256(blob).digest() + blob


def fixture(tmp_path):
    first, second, player = [tmp_path / n for n in ('a', 'b', 'player')]
    for p in (first, second, player):
        p.mkdir()
    for name in ('ArTonelico.exe', 'source-binding.json', 'dxcompiler.dll', 'dxil.dll'):
        (player / name).write_bytes(name.encode())
    name = '9f' * 32 + '.dxil'
    for p in (first, second):
        (p / name).write_bytes(witness(0x34))
    return first, second, player, name


def test_pack_requires_reproduced_bytecode_and_pins_output(tmp_path):
    first, second, player, name = fixture(tmp_path)
    path = tmp_path / 'input.zip'
    expected = pack(first, second, player, path)
    manifest, entries = decode(path, expected)
    assert list(entries) == [name[:-5]]
    assert manifest['compiler_sha256'] == hashlib.sha256(b'dxcompiler.dll').hexdigest()
    verify_player(manifest, player)
    (player / 'dxil.dll').write_bytes(b'different validator')
    with pytest.raises(ValueError, match='qualified PLAYER: dxil.dll'):
        verify_player(manifest, player)
    out = tmp_path / 'at1_dxc_precompiled_data.hpp'
    header(path, expected, out)
    with pytest.raises(ValueError, match='untrusted DXIL pack'):
        decode(path, 'a0' * 32)
    with pytest.raises(FileExistsError):
        header(path, expected, out)
    (second / name).write_bytes(witness(0x35))
    with pytest.raises(ValueError, match='different keys or bytecode'):
        pack(first, second, player, tmp_path / 'drift.zip')


def test_bad_seed_extent_and_archive_member_refused(tmp_path):
    first, second, player, name = fixture(tmp_path)
    p = first / name
    real = p.read_bytes()
    p.write_bytes(real[:-1] + bytes([real[-1] ^ 1]))
    with pytest.raises(ValueError, match='witness digest mismatch'):
        pack(first, second, player, tmp_path / 'corrupt.zip')
    p.write_bytes(real)
    path = tmp_path / 'pack.zip'
    pack(first, second, player, path)
    with ZipFile(path, 'a') as z:
        z.writestr('foreign.txt', b'data')
    with pytest.raises(ValueError, match='unexpected archive member names'):
        decode(path, hashlib.sha256(path.read_bytes()).hexdigest())


def test_generated_header_supplies_the_exact_decoded_bytecodes(tmp_path):
    first, second, player, _ = fixture(tmp_path)
    for directory in (first, second):
        (directory / ('01' * 32 + '.dxil')).write_bytes(witness(0xA7))
    archive = tmp_path / 'bytecodes.zip'
    expected = pack(first, second, player, archive)
    manifest, entries = decode(archive, expected)
    header(archive, expected, tmp_path / 'at1_dxc_precompiled_data.hpp')
    source = tmp_path / 'consume.cpp'
    source.write_text(r'''#include "at1_dxc_precompiled_data.hpp"
#include <cassert>
#include <cstdio>
int main() {
    using namespace at1::dxc_precompiled;
    assert(sorted_unique(kBytecodes));
    for (const auto &entry : kBytecodes) {
        for (auto byte : entry.key) std::printf("%02x", unsigned(byte));
        std::printf(":");
        for (auto byte : entry.blob) std::printf("%02x", unsigned(byte));
        std::printf(":");
        for (auto byte : entry.sha256) std::printf("%02x", unsigned(byte));
        std::printf("\n");
    }
}
''')
    compiler = shlex.split(os.environ.get('CXX', 'c++'))
    if not compiler or not shutil.which(compiler[0]):
        pytest.skip('C++20 compiler unavailable')
    binary = tmp_path / 'consume'
    result = subprocess.run([*compiler, '-std=c++20', '-I' + str(tmp_path),
                             '-I' + str(Path(__file__).resolve().parents[2] / 'native'),
                             str(source), '-o', str(binary)], capture_output=True, text=True, timeout=60)
    assert result.returncode == 0, result.stdout + result.stderr
    result = subprocess.run([str(binary)], capture_output=True, text=True, timeout=30)
    assert result.returncode == 0, result.stdout + result.stderr
    actual = {}
    for line in result.stdout.splitlines():
        key, payload, digest = line.split(':')
        assert key not in actual
        actual[key] = bytes.fromhex(payload)
        assert digest == hashlib.sha256(actual[key]).hexdigest()
    assert actual == entries
