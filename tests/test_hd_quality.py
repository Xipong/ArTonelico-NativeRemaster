"""Independent Pillow DDS differential of canonical C++ and lowered WGSL.
CPU-only: no game/device/window; original pack is opened read-only, one DDS only.
Run under agent-storage; AT1_HD_READONLY_PACK opts into the supplied sample.
"""
from pathlib import Path
import hashlib
import io
import json
import os
import re
import shlex
import struct
import subprocess
import unittest

from PIL import Image
import numpy as np

P = Path(__file__).resolve().parents[1]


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
        cls.out = Path(os.environ['AGENT_OUT_DIR'])
        # Reuse the established literal lowering contract; this is arithmetic
        # evidence, not Naga/backend validation.
        wgsl = (P/'native/at1_hd_sampling.wgsl').read_text()
        text = re.sub(r'//[^\n]*', '', wgsl)
        text = re.sub(r'override HAS_HD: bool = false;', '', text)
        text = text.replace('vec3<u32>', 'U3')
        def function(m):
            params = re.sub(r'(\w+): (\w+)', r'\2 \1', m[2])
            return m[3]+' '+m[1]+'('+params+') {'
        text = re.sub(r'fn (\w+)\(([^)]*)\) -> (\w+) \{', function, text)
        text = re.sub(r'\b(?:let|var) (\w+) =', r'auto \1 =', text)
        text = re.sub(r'case (\d+u) \{', r'case \1: {', text)
        text = text.replace('default {', 'default: {').replace('switch m {', 'switch (m) {')
        (cls.out/'native_hd_sampling_cpu.hpp').write_text(text)
        (cls.out/'replacement_stream.hpp').write_bytes((P/'upstream/runtime/runtime/src/gs/gpu/replacement_stream.hpp').read_bytes())
        cls.binary = cls.out/'hd-quality'
        flags = ['-std=c++20', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-Wno-return-type', '-ffp-contract=off']
        if os.environ.get('AT1_HD_SANITIZE') == '1':
            flags += ['-fsanitize=address,undefined', '-fno-omit-frame-pointer', '-no-pie']
        command = [*shlex.split(os.environ.get('CXX', 'clang++')), *flags,
                   *['-I'+str(p) for p in (cls.out, P/'native', P/'src', P/'tests')],
                   str(P/'tests/hd_quality_native.cpp'), str(P/'native/at1_hd_textures.cpp'),
                   '-o', str(cls.binary)]
        subprocess.run(command, check=True, capture_output=True, text=True, timeout=180)

    def decode(self, path):
        proc = subprocess.run([str(self.binary), str(path), str(self.out/'cpu.rgba'),
                               str(self.out/'wgsl.rgba')], capture_output=True, text=True, timeout=60)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        samples = [line.split()[1:] for line in proc.stdout.splitlines() if line.startswith('HD_SAMPLE ')]
        return [(self.out/name).read_bytes() for name in ('cpu.rgba', 'wgsl.rgba')], samples

    def compare(self, path, source):
        with Image.open(io.BytesIO(source)) as image:
            width, height = image.size
            reference = image.convert('RGBA').tobytes()
        (cpu, shader), samples = self.decode(path)
        self.assertEqual(cpu, shader, 'CPU and production WGSL arithmetic differ')
        expected_sampling = 9*8*4*2 if width%4 == 0 and height%4 == 0 else 0
        self.assertEqual(len(samples), expected_sampling, 'fractional/filter reference cases were not executed')
        rgba = np.frombuffer(reference, np.uint8).reshape(height, width, 4)
        for mx, my, linear, u, v, result in samples:
            mx, my, linear, result = map(int, (mx, my, linear, result))
            # Independent reference operates on Pillow's fully decoded image,
            # not BC blocks or production hd_wrap/hd_tap/CPU decoder helpers.
            def tap(x, y):
                x = min(max(x, 0), width-1) if mx else x % width
                y = min(max(y, 0), height-1) if my else y % height
                return rgba[y, x].astype(np.float64)
            x, y = float(u)*4, float(v)*4
            if linear:
                x -= 0.5; y -= 0.5
                ix, iy = int(np.floor(x)), int(np.floor(y))
                fx, fy = x-ix, y-iy
                top = tap(ix, iy)*(1-fx) + tap(ix+1, iy)*fx
                bottom = tap(ix, iy+1)*(1-fx) + tap(ix+1, iy+1)*fx
                expected = np.floor(top*(1-fy) + bottom*fy + 0.5).astype(np.uint8).tobytes()
            else:
                expected = tap(int(np.floor(x)), int(np.floor(y))).astype(np.uint8).tobytes()
            self.assertEqual(result.to_bytes(4, 'little'), expected, (mx, my, linear, u, v))
        a = np.frombuffer(cpu, np.uint8).astype(np.int16).reshape(-1, 4)
        b = np.frombuffer(reference, np.uint8).astype(np.int16).reshape(-1, 4)
        error = np.abs(a-b)
        receipt = {'sample': path.name, 'dds_sha256': hashlib.sha256(source).hexdigest(),
                   'pixels': len(a), 'sampling_checks': len(samples),
                   'different_pixels': int(np.any(error, axis=1).sum()),
                   'max_rgba_error': error.max(axis=0).tolist(),
                   'native_rgba_sha256': hashlib.sha256(cpu).hexdigest(),
                   'pillow_rgba_sha256': hashlib.sha256(reference).hexdigest()}
        print(json.dumps(receipt, sort_keys=True))
        self.assertEqual(receipt['different_pixels'], 0, receipt)
        return receipt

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
                proc = subprocess.run([str(self.binary), str(path), str(self.out/'unused'), '--fallback'],
                                      capture_output=True, text=True, timeout=60)
                self.assertEqual(proc.returncode, 0, proc.stderr)
                self.assertIn('HD_QUALITY_ORIGINAL_FALLBACK PASS', proc.stdout)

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
