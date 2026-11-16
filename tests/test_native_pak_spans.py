"""Verified native transfer snapshots; no original game assets are required."""
import importlib.util
import json
import os
from pathlib import Path
import shlex
import struct
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('span_game_data', ROOT / 'tools/build_game_data.py')
game_data = importlib.util.module_from_spec(spec)
spec.loader.exec_module(game_data)


@pytest.fixture(scope='module')
def executable(tmp_path_factory):
    binary = tmp_path_factory.mktemp('native-pak-spans') / 'spans'
    flags = ['-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror', '-pthread']
    if os.environ.get('AT1_FILE_IO_SANITIZE') == '1':
        flags += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                  '-fno-omit-frame-pointer', '-no-pie']
    command = [*shlex.split(os.environ.get('CXX', 'g++')), *flags,
               '-I' + str(ROOT / 'native'), str(ROOT / 'tests/native_pak_spans_cpu.cpp'),
               str(ROOT / 'native/at1_game_data_pak.cpp'), '-o', str(binary)]
    result = subprocess.run(command, capture_output=True, text=True, timeout=120)
    assert result.returncode == 0, result.stdout + result.stderr
    return binary


@pytest.fixture
def payload(tmp_path):
    root = tmp_path / 'данные с пробелами'
    root.mkdir()
    source, pack = root / 'source.iso', root / 'disc.at1pak'
    data = bytearray((i * 13 + i // 257) & 255 for i in range(10 * game_data.BLOCK + game_data.SECTOR))
    data[3 * game_data.BLOCK:4 * game_data.BLOCK] = bytes(game_data.BLOCK)
    source.write_bytes(data)
    game_data.write_pak(source, pack)
    return source, pack


@pytest.mark.parametrize('mode', ['spans', 'crc', 'truncated'])
def test_verified_pinned_transfers(executable, payload, mode):
    source, pack = payload
    if mode == 'crc':
        data = bytearray(pack.read_bytes())
        offset, size, _ = struct.unpack_from('<QII', data, 128 + 9 * 16)
        assert size == game_data.BLOCK
        data[offset + size - 1] ^= 1
        pack.write_bytes(data)
    result = subprocess.run([str(executable), mode, str(pack), str(source)],
                            capture_output=True, text=True, timeout=60)
    assert result.returncode == 0, result.stdout + result.stderr
    report = json.loads(result.stdout)
    assert report['case'] == mode and report['checks'] >= 9
    if mode == 'spans':
        assert report['allocation_refusals'] > 4
    print(result.stdout.strip())
