"""Compare decoded replacement pixels with Pillow using synthetic and optional retail DDS files."""
from pathlib import Path
import hashlib
import io
import json
import os
import tempfile
import shlex
import struct
import subprocess
import sys
import unittest
from unittest import mock

from PIL import Image
import numpy as np

P = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(P / 'tests'))
from native_fixture_build import core_includes
GPU = P / 'upstream/runtime/runtime/src/render/gpu'


def dds(width, height, fourcc, blocks):
    header = bytearray(128)
    for pos, value in ((0, 0x20534444), (4, 124), (8, 0x81007),
                       (12, height), (16, width), (20, len(blocks)),
                       (76, 32), (80, 4), (84, int.from_bytes(fourcc, 'little')),
                       (108, 0x1000)):
        struct.pack_into('<I', header, pos, value)
    return bytes(header) + blocks


class HDQuality(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        scratch = tempfile.TemporaryDirectory(dir=os.environ.get('AGENT_OUT_DIR'))
        cls.addClassCleanup(scratch.cleanup)
        cls.out = Path(scratch.name)
        cls.binary = cls.out/'hd-quality'
        flags = ['-std=c++20', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-ffp-contract=off']
        if os.environ.get('AT1_HD_SANITIZE') == '1':
            flags += ['-fsanitize=address,undefined', '-fno-omit-frame-pointer', '-no-pie']
        command = [*shlex.split(os.environ.get('CXX', 'clang++')), *flags,
                   *['-I'+str(p) for p in (cls.out, GPU, P/'native', P/'upstream/runtime/runtime/include', *core_includes())],
                   str(P/'tests/rendering/textures/hd_quality_native.cpp'), str(GPU/'at1_hd_textures.cpp'),
                   '-o', str(cls.binary)]
        result = subprocess.run(command, capture_output=True, text=True, timeout=180)
        if result.returncode:
            raise RuntimeError(result.stderr)

    def compare(self, path, source):
        with Image.open(io.BytesIO(source)) as image:
            reference = image.convert('RGBA').tobytes()
        output = self.out / 'decoded.rgba'
        subprocess.run([self.binary, path, output], cwd=self.out, check=True, timeout=60)
        cpu = output.read_bytes()
        self.assertEqual(len(cpu), len(reference), "decoded RGBA extent")
        a = np.frombuffer(cpu, np.uint8).astype(np.int16).reshape(-1, 4)
        b = np.frombuffer(reference, np.uint8).astype(np.int16).reshape(-1, 4)
        error = np.abs(a-b)
        receipt = {'sample': path.name, 'dds_sha256': hashlib.sha256(source).hexdigest(),
                   'pixels': len(a),
                   'different_pixels': int(np.any(error, axis=1).sum()),
                   'max_rgba_error': error.max(axis=0).tolist(),
                   'native_rgba_sha256': hashlib.sha256(cpu).hexdigest(),
                   'pillow_rgba_sha256': hashlib.sha256(reference).hexdigest()}
        print(json.dumps(receipt, sort_keys=True))
        self.assertEqual(receipt['different_pixels'], 0, receipt)
        return receipt

    def test_truncated_uniform_pixels_fail_extent(self):
        source = dds(4, 4, b'DXT1', struct.pack('<HHI', 0xffff, 0xffff, 0))
        path = self.out / 'uniform.dds'
        path.write_bytes(source)

        def truncated(command, **kwargs):
            command[-1].write_bytes(bytes((255, 255, 255, 255)))

        with mock.patch.object(subprocess, 'run', side_effect=truncated):
            with self.assertRaisesRegex(AssertionError, 'decoded RGBA extent'):
                self.compare(path, source)

    def test_independent_bc1_bc2_bc3_reference(self):
        # Endpoints both orders, all selectors incl. BC3 cross-word indices;
        # NPOT dimensions exercise final partial blocks. Generated, no artwork.
        seed = np.random.default_rng(821)
        for fourcc, stride in ((b'DXT1', 8), (b'DXT3', 16), (b'DXT5', 16)):
            with self.subTest(fourcc=fourcc):
                blocks = seed.integers(0, 256, 16*stride, dtype=np.uint8).tobytes()
                source = dds(13, 15, fourcc, blocks)
                path = self.out/'generated.dds'; path.write_bytes(source)
                self.compare(path, source)

    def test_legacy_alpha_hint_uses_supported_bc_decoder(self):
        # DDPF_ALPHAPIXELS is an alpha hint, not a competing pixel encoding.
        # FOURCC still selects the same straight-alpha BC payload. In particular
        # BC1's transparent selector must not become opaque or be alpha-scaled.
        for fourcc, block in ((b'DXT1', struct.pack('<HHI', 0, 65535, 0xe4e4e4e4)),
                              (b'DXT3', bytes.fromhex('1032547698badcfe') + struct.pack('<HHI', 0, 65535, 0xe4e4e4e4)),
                              (b'DXT5', bytes.fromhex('800088c6fa88c6fa') + struct.pack('<HHI', 0, 65535, 0xe4e4e4e4))):
            with self.subTest(fourcc=fourcc):
                source = bytearray(dds(4, 4, fourcc, block))
                struct.pack_into('<I', source, 80, 5)  # FOURCC | ALPHAPIXELS
                path = self.out/'alpha-hint.dds'; path.write_bytes(source)
                self.compare(path, source)

    def test_lossless_rgba_and_bgra_match_the_decoded_pixels(self):
        width, height = 12, 4
        for bgra in (False, True):
            with self.subTest(bgra=bgra):
                channels = [(13*x, 23*y, 97, 9*x+6*y) for y in range(height) for x in range(width)]
                payload = b''.join(bytes((b, g, r, a) if bgra else (r, g, b, a)) for r, g, b, a in channels)
                header = bytearray(dds(width, height, b'\0'*4, payload)[:128])
                struct.pack_into('<I', header, 8, 0x100f)  # pitch, not compressed linear size
                struct.pack_into('<I', header, 20, width*4)
                red, blue = (0xff0000, 0xff) if bgra else (0xff, 0xff0000)
                struct.pack_into('<7I', header, 80, 0x41, 0, 32, red, 0xff00, blue, 0xff000000)
                source = bytes(header) + payload
                path = self.out/'lossless.dds'; path.write_bytes(source)
                self.compare(path, source)

    def test_dx10_straight_unorm_uses_existing_bc_formats(self):
        block = bytes.fromhex('800088c6fa88c6fa') + struct.pack('<HHI', 0xf800, 0x07e0, 0xe4e4e4e4)
        for fourcc, fmt in ((b'DXT1', 71), (b'DXT3', 74), (b'DXT5', 77)):
            with self.subTest(fmt=fmt):
                payload = block[8:] if fmt == 71 else block
                legacy = dds(4, 4, fourcc, payload)
                header = bytearray(legacy[:128]); header[84:88] = b'DX10'
                source = bytes(header) + struct.pack('<5I', fmt, 3, 0, 1, 1) + payload
                path = self.out/'dx10.dds'; path.write_bytes(source)
                self.compare(path, source)

    def test_unsupported_replacement_keeps_original_fallback(self):
        source = dds(4, 4, b'DXT5', bytes.fromhex('800088c6fa88c6fa') + struct.pack('<HHI', 0, 65535, 0xe4e4e4e4))
        cases = []
        # Admit only the new optional alpha-presence hint, not alpha-only/RGB,
        # missing FOURCC or a premultiplied flag/format.
        for flags in (0, 1, 6, 0x44, 0x8004):
            bad = bytearray(source); struct.pack_into('<I', bad, 80, flags)
            cases.append((f'pixel-flags-{flags:x}', bad))
        for fourcc in (b'DXT2', b'DXT4'):
            bad = bytearray(source); bad[84:88] = fourcc
            cases.append((fourcc.decode(), bad))
        header = bytearray(source[:128]); header[84:88] = b'DX10'
        for name, fmt, alpha, count in (('srgb', 78, 1, 1), ('typeless', 76, 1, 1),
                                        ('premultiplied', 77, 2, 1), ('array', 77, 1, 2)):
            cases.append((name, header + struct.pack('<5I', fmt, 3, 0, count, alpha) + source[128:]))
        cases.append(('truncated', source[:-1]))
        for name, bad in cases:
            with self.subTest(case=name):
                path = self.out/'unsupported.dds'; path.write_bytes(bad)
                subprocess.run([self.binary, path, '--fallback'], cwd=self.out, check=True, timeout=60)

    @unittest.skipUnless(os.environ.get('AT1_HD_READONLY_PACK'), 'supplied pack sample is opt-in')
    def test_one_readonly_real_pack_dds(self):
        root = Path(os.environ['AT1_HD_READONLY_PACK'])
        if (root/'replacements').is_dir():
            root /= 'replacements'
        # Supplied pack is flat. No drive search, traversal, bulk decode or copy.
        with os.scandir(root) as entries:
            sample = next(Path(e.path) for e in entries if e.name.lower().endswith('.dds') and e.is_file(follow_symlinks=False))
        before = sample.stat()
        self.assertLessEqual(before.st_size, 8 << 20)
        source = sample.read_bytes()
        receipt = self.compare(sample, source)
        after = sample.stat()
        self.assertEqual((before.st_size, before.st_mtime_ns), (after.st_size, after.st_mtime_ns))
        (self.out/'hd-quality-real.json').write_text(json.dumps(receipt, indent=2)+'\n')


if __name__ == '__main__':
    unittest.main()
