"""Owned HD sources, immutable palette history and production shader sampling."""
from pathlib import Path
import os
import re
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

    def test_production_wgsl_replacement_addressing(self):
        # Literal mechanical lowering of this bounded snippet, not a WGSL parser
        # or proof of backend acceptance. No hand-copied BC decoder under test.
        text = re.sub(r'//[^\n]*', '', (G/'hwdraw.wgsl').read_text())
        names = ('unpack', 'pc_hd_wrap', 'pc_hd_tap', 'pc_hd_texture', 'pc_hd_linear',
                 'pc_round_sample', 'source_texture_has_alpha_test', 'pc_hd_sample')
        # Top-level closing braces own their own line in the shipped shader.
        def definition(start):
            found = re.search(rf'^{start}.*?^\}}', text, re.M | re.S)
            if found is None:
                self.fail(f'No shader definition for {start}')
            return found[0]
        definitions = [definition(r'struct SceneTexture \{')+';']
        definitions += [definition(rf'fn {name}\(') for name in names]
        text = '\n'.join(definitions).replace('vec3<u32>', 'U3')
        text = text.replace('vec4f', 'vec4<f32>').replace('vec2i', 'vec2<i32>')
        text = text.replace('vec2u', 'vec2<u32>').replace('vec2f', 'vec2<f32>')
        text = text.replace('world_bounds.xy', 'vec2<f32>(world_bounds.x, world_bounds.y)')
        text = text.replace('world_bounds.zw', 'vec2<f32>(world_bounds.z, world_bounds.w)')
        text = re.sub(r'(?m)^(\s+)(\w+): ([\w<>]+),$', r'\1\3 \2;', text)
        def function(m):
            params = re.sub(r'(\w+): ([\w<>]+)', r'\2 \1', m[2])
            return m[3]+' '+m[1]+'('+params+') {'
        text = re.sub(r'fn (\w+)\(([^)]*)\) -> ([\w<>]+) \{', function, text)
        text = re.sub(r'\b(?:let|var) (\w+)\s*=', r'auto \1 =', text)
        text = re.sub(r'case (\d+u) \{', r'case \1: {', text)
        text = text.replace('default {', 'default: {').replace('switch m {', 'switch (m) {')
        self.assertNotRegex(text, r'\b(fn|let|var|override)\b')
        (self.out/'native_hd_sampling_cpu.hpp').write_text(text)
        binary = self.compile(P/'tests/native_hd_sampling_cpu.cpp', 'hd-sampling')
        p = self.run_binary(binary)
        self.assertIn('NATIVE_HD_SAMPLING_CPU PASS', p.stdout)


if __name__ == '__main__':
    unittest.main()
