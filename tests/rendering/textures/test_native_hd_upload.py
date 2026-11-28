"""Production upload unpacking against bit oracle, real GS masks and exact tails."""
from pathlib import Path
import os
import shlex
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]


def compile_fixture(output, source=None, sanitize=True):
    runtime = ROOT / 'upstream/runtime'
    gpu = runtime / 'runtime/src/gs/gpu'
    vendor = Path(os.environ.get('AT1_WGPU_ROOT', ROOT / 'tests/vendor/wgpu-native'))
    flags = ['-std=c++20', '-O1' if sanitize else '-O3', '-DPS2_GPU', '-pthread',
             '-fno-access-control', '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
             '-Wall', '-Wextra', '-Werror', '-Wno-unused-function', '-Wno-missing-field-initializers']
    if sanitize:
        flags += ['-g', '-fsanitize=address,undefined', '-fno-omit-frame-pointer', '-no-pie']
    includes = ['-I' + str(path) for path in (output.parent, gpu, runtime / 'runtime/src',
                runtime / 'runtime/include', runtime / 'engine/include', ROOT / 'native', ROOT / 'tests',
                vendor / 'include')]
    subprocess.run([*shlex.split(os.environ.get('CXX', 'g++')), *flags, *includes,
                    str(ROOT / 'tests/rendering/textures/native_hd_upload_cpu.cpp'), str(source or gpu / 'at1_hd_textures.cpp'),
                    '-o', str(output)], check=True, timeout=180)


class Upload(unittest.TestCase):
    def test_exact_upload_bits_and_shadow(self):
        with tempfile.TemporaryDirectory() as temporary:
            binary = Path(temporary) / 'upload-test'
            compile_fixture(binary)
            env = {k: v for k, v in os.environ.items() if not k.startswith('PS2_')}
            env['ASAN_OPTIONS'] = 'detect_leaks=0'
            result = subprocess.run([str(binary)], env=env, capture_output=True, text=True, timeout=90)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn('NATIVE_HD_UPLOAD PASS', result.stdout)
            print(result.stdout.strip())

    def test_single_source(self):
        self.assertFalse((ROOT / 'native/at1_hd_textures.cpp').exists())
        self.assertTrue((ROOT / 'upstream/runtime/runtime/src/gs/gpu/at1_hd_textures.cpp').is_file())


if __name__ == '__main__':
    unittest.main()
