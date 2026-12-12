"""Independent ADX inputs and pinned original block for installed-track tests."""
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from adx_differential import STEREO, STEREO_ROUTINE, decoder_binary, instrumented, write_job_oracle
from aot_slices import block as aot_block
from aot_stage import sha
from at1_iso_root import ELF_SHA256
from retail_tracks import retail_tracks
from test_adx_original_coefficients import original_coefficients


def stereo_block(source):
    start = source.index(f'L_{STEREO.block}:\n')
    return source[start:source.index(STEREO.epilogue, start)]


class RetailAdx(unittest.TestCase):
    def setUp(self):
        if not all(os.environ.get(key) for key in ('AT1_GENERATED', 'AT1_ELF', 'AT1_INSTALLED_TEST_DATA')):
            self.skipTest('private generated units, retail ELF and installed tracks required')
        self.assertTrue(Path(os.environ['AT1_ELF']).is_file(), 'configured AT1_ELF unavailable')
        raw, self.elf, self.product = instrumented()
        self.boot = self.elf.read_bytes()
        self.assertEqual(sha(self.boot), ELF_SHA256)
        self.coefficients = original_coefficients(raw, self.elf)
        self.assertEqual(self.coefficients, (7400, -3342))
        self.tracks = retail_tracks(os.environ['AT1_INSTALLED_TEST_DATA'])
        self.assertEqual(len(self.tracks), 121)

    def build(self, directory, mode):
        if mode == 'scheduler':
            write_job_oracle(directory / 'native_adx_scheduler_aot.inc', self.product, scheduler=True)
        else:
            begin, end, digest = STEREO_ROUTINE
            routine = aot_block(self.product.original[STEREO.unit].decode(), begin, end)
            self.assertEqual(sha(routine.encode()), digest)
            original = stereo_block(routine)
            self.assertEqual(sha(self.boot[0x3c0418-0xff000:0x3c0674-0xff000]), STEREO.block_elf_sha)
            native = stereo_block(self.product.files[STEREO.unit].decode())
            self.assertIn(f"ps2::at1_native_music::{STEREO.decoder}(c)", native)
            with (directory / 'native_adx_real_aot.inc').open('w') as stream:
                for name, body in [('original_block', original), ('native_block', native)]:
                    print(f'namespace {name} {{using namespace ps2; void run(Cpu &c) {{',
                          body, 'L_003C06AC: return;}}', sep='\n', file=stream)
        return decoder_binary(directory, 'native_adx_real_' + mode,
                              warnings=mode != 'scheduler', lossless=mode == 'loop')

    def read_track(self, member, *, prefix=None):
        with self.tracks[member].open('rb') as stream:
            h = stream.read(56 if prefix is None else 40)
            self.assertEqual(h[:2], b'\x80\0')
            self.assertEqual(h[4:8], bytes((3, 18, 4, 2)))
            self.assertEqual(h[18:20], b'\x04\0')
            rate, frames, cutoff = struct.unpack_from('>IIH', h, 8)
            self.assertEqual((rate, cutoff), (48000, 500))
            self.assertGreater(frames, 0)
            offset = struct.unpack_from('>H', h, 2)[0] + 4
            blocks = (frames + 31) // 32
            size = 36 * (min(blocks, prefix) if prefix else blocks)
            self.assertLessEqual(offset + size, self.tracks[member].stat().st_size, member)
            stream.seek(offset)
            data = stream.read(size)
            self.assertEqual(len(data), size, member)
        return h, frames, offset, struct.unpack_from('>4h', h, 24), data

    def record(self, fields, history, data):
        values = (*fields, *history, *self.coefficients, data.hex())
        return ' '.join(map(str, values))

    def report(self, binary, records, *args, timeout=180):
        result = subprocess.run([binary, self.elf, *args], input='\n'.join(records) + '\n',
                                text=True, capture_output=True, timeout=timeout)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        print(result.stdout, end='')
        return json.loads(result.stdout)
