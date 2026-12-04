"""Owned HD sources and immutable palette history."""
from pathlib import Path
import os
import shlex
import subprocess
import tempfile
import unittest

P = Path(__file__).resolve().parents[1]
R = Path(os.environ.get('AT1_RUNTIME_ROOT', P / 'upstream/runtime'))
G = R / 'runtime/src/render/gpu'

class NativeHD(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temporary = tempfile.TemporaryDirectory(prefix='native-hd-')
        cls.out = Path(os.environ.get('AGENT_OUT_DIR', cls.temporary.name))
        cls.out.mkdir(parents=True, exist_ok=True)
        cls.flags = ['-std=c++20', '-O1', '-g', '-ffp-contract=off', '-pthread',
                     '-Wall', '-Wextra', '-Werror']
        if os.environ.get('AT1_HD_SANITIZE') == '1':
            cls.flags += ['-fsanitize=address,undefined', '-fno-omit-frame-pointer', '-no-pie']
        cls.includes = ['-I' + str(p) for p in (cls.out, G, P/'native', P/'tests')]
        cls.binary = cls.compile(P/'tests/native_hd_owned_source_cpu.cpp', 'hd-owned-source')

    @classmethod
    def tearDownClass(cls):
        cls.temporary.cleanup()

    @classmethod
    def compile(cls, fixture, name):
        binary = cls.out/name
        result = subprocess.run([*shlex.split(os.environ.get('CXX', 'g++')), *cls.flags, *cls.includes,
                                 str(fixture), str(G/'at1_hd_textures.cpp'), '-o', str(binary)],
                                capture_output=True, text=True, timeout=180)
        if result.returncode:
            raise RuntimeError(result.stdout + result.stderr)
        return binary

    def run_binary(self, binary, args=(), code=0):
        env = {key: value for key, value in os.environ.items() if not key.startswith('PS2_')}
        result = subprocess.run([str(binary), *map(str, args)], env=env,
                                capture_output=True, text=True, timeout=90)
        self.assertEqual(result.returncode, code, result.stdout + result.stderr)
        print(result.stdout.strip())
        return result

    def test_owned_sources_keep_frozen_dds_names_and_palette_history(self):
        result = self.run_binary(self.binary, [self.out/'owned-source'])
        self.assertIn('NATIVE_HD_OWNED_SOURCE PASS', result.stdout)

if __name__ == '__main__':
    unittest.main()
