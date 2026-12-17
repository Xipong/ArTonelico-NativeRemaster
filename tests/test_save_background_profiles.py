"""Unmodified retail IPU inputs are local only. No PLAYER, game assets or saves in Git."""
import os
from pathlib import Path
import shlex
import struct
import subprocess
import sys
import zlib

import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import build_save_backgrounds as pack


def crc(body):
    return body + struct.pack('<I', zlib.crc32(body))


def legacy(data):
    result = bytearray(b'AT1SAVB1') + data[8:20]
    pos = 20
    for guard in (0xb3071d486a079ddd, 0xfd8f2f026f4fa3e9, 0x9e568b40456f91f7):
        size = struct.unpack_from('<I', data, pos + 8)[0]
        result += data[pos:pos + 12] + struct.pack('<Q', guard)
        result += data[pos + 28:pos + 28 + size]  # same coordinates and replacement RGB
        pos += 28 + size
    assert pos == len(data) - 4
    return crc(result)


def exercise(tmp_path, assets, binary, current=None):
    before, after, flat = [tmp_path / s for s in ('original', 'edited', 'flat')]
    for folder in (before, after, flat):
        folder.mkdir()
    def run(file, kind, exe=binary):
        subprocess.run([exe, assets, file, kind], check=True, timeout=20, stdout=subprocess.PIPE)
    run(tmp_path, 'prepare')
    out = tmp_path / 'new.at1savebg'
    subprocess.run([sys.executable, ROOT / 'tools/build_save_backgrounds.py',
                    before, after, out], check=True)
    run(out, 'v2')
    run(out, 'stock')
    data = out.read_bytes()
    old = tmp_path / 'old.at1savebg'
    old.write_bytes(legacy(data))
    run(old, 'v1')
    if current:
        run(out, 'invalid', current)
        run(old, 'v1', current)
        run(old, 'stock', current)
    # Repair the CRC for every structural/identity test so a generic
    # corruption check cannot hide a permissive source admission.
    bad = tmp_path / 'bad.at1savebg'
    def rejected(blob):
        bad.write_bytes(blob)
        run(bad, 'invalid')
    for at in (7, 12, 20, 32, 40, 20 + 58 + 12, 20 + 116 + 20):
        copy = bytearray(data[:-4])
        copy[at] ^= 1
        rejected(crc(copy))
    for coordinate in (0, 6698):
        copy = bytearray(data[:-4])
        struct.pack_into('<H', copy, 53, coordinate)
        rejected(crc(copy))
    rejected(crc(data[:-5]))
    rejected(data[:-1] + bytes([data[-1] ^ 1]))
    source = pack.pixels(before, 'SAVE_BG1')
    target = pack.pixels(after, 'SAVE_BG1')
    assert all(a == b for a, b in zip(source[3::4], target[3::4]))
    with pytest.raises(ValueError, match='wrong retail source'):
        pack.phase(0, pack.pixels(flat, 'SAVE_BG1'), target)
    with pytest.raises(ValueError, match='wrong retail source'):
        pack.phase(1, source, target)
    with pytest.raises(ValueError, match='no caption edits'):
        pack.phase(0, source, source)
    for x, y, channel in ((56,350,0),(254,350,0),(57,349,0),(57,384,0),(57,350,3)):
        edited = bytearray(target)
        edited[(y*640+x)*4+channel] ^= 1
        with pytest.raises(ValueError, match='alpha' if channel else 'outside'):
            pack.phase(0, source, edited)


def test_retail_save_profiles(tmp_path):
    if not (assets := os.environ.get('AT1_AUTHENTIC_SAVE_IPU_ROOT')):
        pytest.skip('private SAVE_BG1..3.ipu not supplied')
    runtime = Path(os.environ.get('AT1_RUNTIME', ROOT / 'upstream/runtime')) / 'runtime'
    binary = tmp_path / 'save-profiles'
    subprocess.run([*shlex.split(os.environ.get('CXX', 'clang++')), '-std=c++20', '-O1',
                    '-ffunction-sections', '-fdata-sections', '-I', ROOT / 'native',
                    '-I', runtime / 'include', '-I', runtime / 'src',
                    Path(__file__).with_name('save_background_profiles_cpu.cpp'),
                    runtime / 'src/ipu/ipu.cpp', runtime / 'src/ipu/idct.cpp',
                    '-Wl,--gc-sections', '-o', binary], check=True, timeout=90)
    exercise(tmp_path, assets, binary, os.environ.get('AT1_PRE_V2_SAVE_FIXTURE'))
