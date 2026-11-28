"""The private DXIL compiler input must be reproduced and independently pinned."""
import hashlib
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
    assert 'std::array<Entry,1> kBytecodes' in out.read_text()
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
