"""Decode three retail tracks and compare CPU state, PCM and repeated loop boundaries."""
import hashlib
import json
import os
from pathlib import Path
import shlex
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
from at1_iso_root import ELF_SHA256
from adx_block_oracle import write_stereo_block_oracle
from retail_tracks import retail_tracks
from test_adx_original_coefficients import original_coefficients

# Aligned loop, partial final loop block, partial final track block.
TRACKS = {85: (2425504, 114848, 2418848), 17: (913432, 169792, 897368),
          32: (2969608, 389792, 2949792)}


class RealADXLoop(unittest.TestCase):
    def test_retail_loops(self):
        required = ('AT1_GENERATED', 'AT1_ELF', 'AT1_INSTALLED_TEST_DATA')
        if not all(os.environ.get(key) for key in required):
            self.skipTest('private generated units, retail ELF and installed tracks required')
        generated, elf, game = (Path(os.environ[key]) for key in required)
        boot = elf.read_bytes()
        self.assertEqual(hashlib.sha256(boot).hexdigest(), ELF_SHA256)
        source = (generated / 'unit_00B0.cpp').read_text()
        start = source.index('L_003C0418:\n')
        end = source.index('    set32(c.r[6], ld32((c.r[29].w[0] + 20u)));', start)
        body = source[start:end]
        self.assertEqual(hashlib.sha256(body.encode()).hexdigest(),
                         '550ed47893fc51e1299f182a7e1ecbdd6eee7fe6272e96d64d61236aab25a673')
        self.assertEqual(hashlib.sha256(boot[0x3c0418-0xff000:0x3c0674-0xff000]).hexdigest(),
                         'eae380a0a21f55f5e3e6269566d7ea928d612cc6e1dd31355ae60f7c5069c947')
        coefficients = original_coefficients(generated, elf)
        self.assertEqual(coefficients, (7400, -3342))
        tracks = retail_tracks(game)
        with tempfile.TemporaryDirectory() as folder:
            tmp = Path(folder)
            write_stereo_block_oracle(tmp, body)
            exe = tmp / 'loop'
            iop = ROOT / 'upstream/runtime/runtime/src/iop'
            subprocess.run([*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O2',
                            '-Wall', '-Wextra', '-Werror', '-Wno-unused-label', '-fsanitize=undefined',
                            '-fno-sanitize-recover=all', '-I', tmp, '-I', ROOT / 'native', '-I', iop,
                            '-I', ROOT / 'upstream/runtime/runtime/include',
                            ROOT / 'tests/audio/native_adx_real_loop_cpu.cpp',
                            ROOT / 'native/at1_adx_decoder.cpp', iop / 'native_lossless_music.cpp',
                            '-o', exe], check=True, timeout=90)
            for member, geometry in TRACKS.items():
                with self.subTest(member=member):
                    data = tracks[member].read_bytes()
                    self.assertEqual(data[4:8], bytes((3, 18, 4, 2)))
                    self.assertEqual(data[18:20], b'\x04\x00')
                    self.assertEqual(struct.unpack_from('>H', data, 34)[0], 1)
                    rate, frames, cutoff = struct.unpack_from('>IIH', data, 8)
                    self.assertEqual((rate, cutoff), (48000, 500))
                    start, start_byte, end, end_byte = struct.unpack_from('>4I', data, 40)
                    self.assertEqual((frames, start, end), geometry)
                    offset = struct.unpack_from('>H', data, 2)[0] + 4
                    self.assertEqual(start_byte, offset + start // 32 * 36)
                    self.assertEqual(end_byte, offset + ((end + 31) // 32) * 36)
                    blocks = (frames + 31) // 32
                    payload = data[offset:offset + blocks * 36]
                    self.assertEqual(len(payload), blocks * 36)
                    history = struct.unpack_from('>4h', data, 24)
                    record = ' '.join(map(str, (member, *geometry, *history, *coefficients)))
                    result = subprocess.run([exe, elf, tmp / 'reference.wav'],
                                            input=f'{record} {payload.hex()}\n', text=True,
                                            capture_output=True, check=True, timeout=180)
                    report = json.loads(result.stdout)
                    self.assertEqual((report['member'], report['blocks']), (member, blocks))
                    self.assertTrue(report['full_cpu_and_ram_equal'])
                    self.assertTrue(report['saved_history_seam_equal'])
                    self.assertEqual(report['catalog_seam_wraps'], 3)
                    if member == 85:
                        self.assertTrue(report['zero_history_changed_seam'])


if __name__ == '__main__':
    unittest.main()
