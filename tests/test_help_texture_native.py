"""Source-bound retail TIM producer + actual native HD consumer, CPU only.
The original TIM asset and unmodified AOT unit are supplied explicitly.
"""
import hashlib
import json
import os
from pathlib import Path
import shlex
import subprocess
import unittest
from aot_slices import unit_source

P = Path(__file__).resolve().parents[1]
ELF_SHA = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
TIM_SHA = '7972a68bd1b2261bfbe8f68bc8f96502ebe8d2c394b2eac0e0e2a0f5c45122b1'

def sha(p):
    return hashlib.sha256(p.read_bytes()).hexdigest()

def slices(generated, output):
    # Whole selected functions. Each removed fallthrough has a trap IN PLACE;
    # unknown calls/labels also trap, not host implementations of TIM conversion.
    source = (generated/'unit_0002.cpp').read_text()
    spans = [(0x108e58,0x109180),(0x109798,0x1098a4),(0x109c24,0x109d88),
             (0x109f70,0x109fac),(0x109fac,0x10a064),(0x10a234,0x10a3a8),(0x10a3a8,0x10a534),
             (0x10a8ac,0x10a994),(0x10aabc,0x10abd8)]
    bodies, bindings = [], {}
    for lo, hi in spans:
        raw = source[source.index(f'L_{lo:08X}:'):source.index(f'L_{hi:08X}:')]
        bindings[f'{lo:08x}-{hi:08x}'] = hashlib.sha256(raw.encode()).hexdigest()
        bodies.append(raw + '\nthrow std::runtime_error("removed original fallthrough");\n')
    body = ''.join(bodies)
    output.write_text('#include "units.hpp"\nnamespace gen { using namespace ps2;\n' +
                      unit_source(source, '0002', body) + '}\n')
    return bindings

class HelpTextureNative(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        required = ('AT1_ELF', 'AT1_AOT_RAW', 'AT1_HELP_TIM')
        if any(not os.environ.get(name) for name in required):
            raise unittest.SkipTest('retail TIM source proof requires AT1_ELF, AT1_AOT_RAW and AT1_HELP_TIM')
        import tempfile
        cls.temporary = tempfile.TemporaryDirectory(prefix='help-native-')
        cls.addClassCleanup(cls.temporary.cleanup)
        cls.out = Path(cls.temporary.name)
        cls.generated = Path(os.environ['AT1_AOT_RAW'])
        cls.elf = Path(os.environ['AT1_ELF'])
        cls.tim = Path(os.environ['AT1_HELP_TIM'])
        assert sha(cls.elf) == ELF_SHA and sha(cls.tim) == TIM_SHA
        assert sha(cls.generated/'unit_0002.cpp') == '55497fca3c28adde60c6d773469aea737b9abac1887add979cbbe88301922fe1'
        binding = slices(cls.generated, cls.out/'help_tim_slices.hpp')
        runtime = P/'upstream/runtime'
        cls.gpu = runtime/'runtime/src/render/gpu'
        cls.flags = ['-std=c++20', '-O1', '-g', '-ffp-contract=off', '-pthread',
                     '-Wall', '-Wextra', '-Werror', '-Wno-unused-label', '-Wno-unused-function']
        if os.environ.get('AT1_HD_SANITIZE') == '1':
            cls.flags += ['-fsanitize=address,undefined', '-fno-omit-frame-pointer', '-no-pie']
        cls.includes = ['-I' + str(path) for path in (cls.out, cls.gpu, runtime/'runtime/src',
                        runtime/'runtime/include', runtime/'core/runtime/include', runtime/'engine/include', runtime/'core/engine/include', cls.generated, P/'native', P/'tests')]
        cls.binary = cls.compile(P/'tests/help_texture_native_cpu.cpp', 'help-native')
        cls.binding = dict(elf_sha256=ELF_SHA, tim_sha256=TIM_SHA, generated=str(cls.generated),
                           generated_unit_sha256=sha(cls.generated/'unit_0002.cpp'), original_spans=binding,
                           runtime='native source ownership and retail converter CPU fixture')

    @classmethod
    def compile(cls, source, name):
        binary = cls.out/name
        result = subprocess.run([*shlex.split(os.environ.get('CXX', 'g++')), *cls.flags, *cls.includes,
                                 str(source), str(cls.gpu/'at1_hd_textures.cpp'), '-o', str(binary)],
                                capture_output=True, text=True, timeout=240)
        if result.returncode:
            raise RuntimeError(result.stdout + result.stderr)
        return binary

    def test_original_help_tim_to_native_pixels_palette_and_localized_dds(self):
        child = {key: value for key, value in os.environ.items() if not key.startswith('PS2_')}
        result = subprocess.run([str(self.binary), str(self.elf), str(self.tim), str(self.out/'help')],
                                env=child, capture_output=True, text=True, timeout=120)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn('HELP_TEXTURE_NATIVE PASS', result.stdout)
        (self.out/'help-native-source-receipt.json').write_text(
            json.dumps({**self.binding, 'result': result.stdout}, indent=2) + '\n')
        print(result.stdout.strip())

if __name__ == '__main__':
    unittest.main()
