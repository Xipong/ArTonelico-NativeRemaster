"""Save/Load pack admission and optional full-frame checks with private IPU stills."""
import os
from pathlib import Path
import struct
import subprocess
import sys
import zlib

from native_fixture_build import NativeProgram, NativeTestCase, SECTIONS, runtime_core

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import build_save_backgrounds as pack

IPU = runtime_core() / 'runtime/src/ipu'
PROGRAM = NativeProgram(
    ('tests/save_background_profiles_cpu.cpp', IPU / 'ipu.cpp', IPU / 'idct.cpp'),
    includes=('native', 'upstream/runtime/runtime/include', 'upstream/runtime/runtime/src'),
    flags=('-O1', *SECTIONS), link=('-Wl,--gc-sections',),
)


def crc(body):
    return body + struct.pack('<I', zlib.crc32(body))


def legacy(data):
    # Test fixture only: identical coordinates and replacement RGB, legacy headers.
    result = bytearray(b'AT1SAVB1') + data[8:20]
    pos = 20
    for guard in (0xb3071d486a079ddd, 0xfd8f2f026f4fa3e9, 0x9e568b40456f91f7):
        size = struct.unpack_from('<I', data, pos + 8)[0]
        result += data[pos:pos + 12] + struct.pack('<Q', guard)
        result += data[pos + 28:pos + 28 + size]
        pos += 28 + size
    assert pos == len(data) - 4
    return crc(result)


class TestSaveBackgroundProfiles(NativeTestCase):
    program = PROGRAM

    def test_block_identities(self):
        binary, = self.executables
        path = binary.parent / 'probe.at1savebg'

        def check(blob, version='invalid'):
            path.write_bytes(blob)
            result = subprocess.run([binary, path], check=True, timeout=10, capture_output=True, text=True)
            self.assertEqual(result.stdout.strip(), version)

        body = bytearray(struct.pack('<8s6H', b'AT1SAVB2', 640, 448, 57, 350, 254, 384))
        for i, (frame, crop) in enumerate(pack.SOURCES):
            body.extend(struct.pack('<IIIQQ', 6 + i, 2, 10, crop, frame))
            body.extend(struct.pack('<H3sH3s', 0, b'abc', 6697, b'def'))
        check(crc(body), 'v2')
        old = legacy(crc(body))
        check(old, 'v1')
        # Repair CRC so neither a bad checksum nor absent game data hides a
        # permissive version, region, selector, count or source check.
        for at in (7, 12, 20, 24, 28, 32, 40, 20 + 38 + 12, 20 + 76 + 20):
            damaged = body.copy()
            damaged[at] ^= 1
            check(crc(damaged))
        for coordinate in (0, 6698):
            damaged = body.copy()
            struct.pack_into('<H', damaged, 20 + 28 + 5, coordinate)
            check(crc(damaged))
        check(crc(body[:-1]))
        check(crc(body + b'\0'))
        check(crc(b'AT1SAVB1' + body[8:]))
        check(crc(b'AT1SAVB2' + old[8:-4]))
        check(crc(old[:32] + struct.pack('<Q', pack.SOURCES[0][1]) + old[40:-4]))

    def test_retail_save_profiles(self):
        if not (assets := os.environ.get('AT1_AUTHENTIC_SAVE_IPU_ROOT')):
            self.skipTest('private SAVE_BG1..3.ipu not supplied')
        binary, = self.executables
        tmp_path = binary.parent
        before, after, flat = [tmp_path / s for s in ('original', 'edited', 'flat')]
        for folder in (before, after, flat):
            folder.mkdir()

        def run(file, kind):
            subprocess.run([binary, assets, file, kind], check=True, timeout=20)

        run(tmp_path, 'prepare')
        out = tmp_path / 'new.at1savebg'
        subprocess.run([sys.executable, ROOT / 'tools/build_save_backgrounds.py',
                        before, after, out], check=True, timeout=30)
        run(out, 'v2')
        run(out, 'stock')
        data = out.read_bytes()
        old = tmp_path / 'old.at1savebg'
        old.write_bytes(legacy(data))
        run(old, 'v1')
        out.write_bytes(data[:-1] + bytes([data[-1] ^ 1]))
        run(out, 'invalid')
        source = pack.pixels(before, 'SAVE_BG1')
        target = pack.pixels(after, 'SAVE_BG1')
        with self.assertRaisesRegex(ValueError, 'wrong retail source'):
            pack.phase(0, pack.pixels(flat, 'SAVE_BG1'), target)
        with self.assertRaisesRegex(ValueError, 'wrong retail source'):
            pack.phase(1, source, target)
        with self.assertRaisesRegex(ValueError, 'no caption edits'):
            pack.phase(0, source, source)
        for x, y, channel in ((56, 350, 0), (254, 350, 0), (57, 349, 0), (57, 384, 0), (57, 350, 3)):
            edited = bytearray(target)
            edited[(y * 640 + x) * 4 + channel] ^= 1
            with self.assertRaisesRegex(ValueError, 'alpha' if channel else 'outside'):
                pack.phase(0, source, edited)
