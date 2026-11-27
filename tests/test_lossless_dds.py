"""CPU parser/decoder regression only; no game or GPU performance assertion."""
from pathlib import Path
import os
import shlex
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
GPU = ROOT / 'upstream/runtime/runtime/src/gs/gpu'

class LosslessDDS(unittest.TestCase):
    def test_authoring_sources_keep_runtime_lossless_formats(self):
        for name in ('at1_hd_textures.cpp', 'at1_hd_textures.hpp', 'at1_dds.hpp', 'at1_dds_file.hpp'):
            self.assertEqual((ROOT/'native'/name).read_bytes(), (GPU/name).read_bytes(), name)
        shader = (ROOT/'native/at1_hd_sampling.wgsl').read_text().strip()
        self.assertEqual((GPU/'hwdraw.wgsl').read_text().count(shader), 1)
        self.assertIn('if (fmt == 4u || fmt == 5u)', shader)

    def test_formats_and_envelope(self):
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / 'dds'
            cmd = shlex.split(os.environ.get('CXX', 'g++')) + [
                '-std=c++20', '-O1', '-g', '-ffunction-sections', '-fdata-sections',
                '-I' + str(GPU), '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
                str(Path(__file__).with_name('lossless_dds.cpp')),
                str(GPU / 'at1_hd_textures.cpp'), '-Wl,--gc-sections', '-o', str(exe)]
            if os.environ.get('AT1_SYSTEM_MENU_SANITIZE') == '1':
                cmd += ['-fsanitize=address,undefined', '-fno-omit-frame-pointer']
            subprocess.run(cmd, check=True)
            subprocess.run([str(exe)], check=True)

if __name__ == '__main__':
    unittest.main()
