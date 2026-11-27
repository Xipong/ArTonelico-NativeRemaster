"""CPU geometry and GPU storage bounds; no separate video configuration CLI."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
MIB = 1 << 20


class NativeContract(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not os.environ.get('AGENT_RUN_DIR'):
            raise RuntimeError('native tests require agent-storage (isolated compiler outputs)')
        cls.temp = tempfile.TemporaryDirectory(prefix='video-', dir=os.environ['AGENT_RUN_DIR'])
        cls.directory = Path(cls.temp.name)
        cls.binary = cls.directory / 'video-contract'
        compiler = shlex.split(os.environ.get('CXX') or shutil.which('c++') or '')
        if not compiler:
            raise RuntimeError('an existing C++17 compiler is required')
        subprocess.run(compiler + ['-std=c++17', '-Wall', '-Wextra', '-Werror',
                                   str(ROOT / 'native/video_options_test.cpp'), '-o', str(cls.binary)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.temp.cleanup()

    def native(self, *args):
        return subprocess.run([str(self.binary), *map(str, args)], text=True, capture_output=True)

    def test_native_bounded_resource_and_percent_contracts(self):
        result = self.native()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('contracts PASS', result.stdout)
        for storage, buffer, expected in [(0, 0, 0), (128 * MIB, 1024 * MIB, 4),
                (256 * MIB, 1024 * MIB, 5), (288 * MIB, 288 * MIB, 6),
                (288 * MIB - 1, 1024 * MIB, 5), (288 * MIB, 288 * MIB - 1, 5),
                (2**64 - 1, 2**64 - 1, 6)]:
            with self.subTest(storage=storage, buffer=buffer):
                result = self.native('bounds', storage, buffer)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(int(result.stdout), expected)

    def test_current_runtime_executes_the_project_contract(self):
        live = ROOT / 'upstream/runtime/runtime/include/ps2/native_video.hpp'
        self.assertEqual(live.read_bytes(), (ROOT / 'native/video_options.hpp').read_bytes())
        projection = ROOT / 'upstream/runtime/runtime/include/at1_camera_projection.hpp'
        self.assertEqual(projection.read_bytes(), (ROOT / 'native/at1_camera_projection.hpp').read_bytes())

    def test_drawable_shape_without_resolution_presets(self):
        for width, height in ((960, 720), (1280, 800), (1600, 1000), (1280, 720), (1680, 720), (1601, 991), (3440, 1440)):
            with self.subTest(width=width,height=height):
                result = self.native('drawable', width, height)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(tuple(map(int, result.stdout.split())), (0,0,width,height))
        self.assertEqual(self.native('drawable', 1001, 777).stdout.strip(), '0 13 1001 750')

    def test_native_aspect_presets_and_extremes(self):
        cases = [
            ((1920, 1080, 0), (240, 0, 1440, 1080)),
            ((1920, 1080, 1), (0, 0, 1920, 1080)),
            ((2560, 1440, 0), (320, 0, 1920, 1440)),
            ((3840, 2160, 1), (0, 0, 3840, 2160)),
            ((3440, 1440, 1), (440, 0, 2560, 1440)),
            ((1001, 777, 0), (0, 13, 1001, 750)),
            ((1001, 777, 1), (0, 107, 1001, 563)),
            ((1080, 1920, 0), (0, 555, 1080, 810)),
            ((1, 1, 1), (0, 0, 1, 1)),
            ((1, 2147483647, 0), (0, 1073741823, 1, 1)),
            ((2147483647, 1, 1), (1073741823, 0, 1, 1)),
            ((2147483647, 2147483647, 0), (0, 268435456, 2147483647, 1610612735)),
        ]
        for (width, height, wide), expected in cases:
            with self.subTest(width=width, height=height, wide=wide):
                result = self.native('fit', width, height, wide)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(tuple(map(int, result.stdout.split())), expected)

    def test_native_initial_size_validation_and_fullscreen_cli_precedence(self):
        cases = [('-', '-', '-', 0, 0, (960, 720, 0)), ('-', '-', '-', 1, 0, (1280, 720, 0)),
                 ('3840', '2160', '1', 0, 0, (3840, 2160, 1)),
                 ('1920', '1080', '0', 0, 1, (1920, 1080, 1)),
                 ('2147483647', '1', '0', 0, 0, (2147483647, 1, 0))]
        for w, h, full, wide, cli, expected in cases:
            result = self.native('initial', w, h, full, wide, cli)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(tuple(map(int, result.stdout.split())), expected)
        for w, h, full in [('1920', '-', '-'), ('-', '1080', '-'), ('', '1080', '-'),
                           ('2147483648', '1080', '-'), ('0', '1080', '-'), ('+1920', '1080', '-'),
                           ('1920', '1080', ''), ('1920', '1080', 'true')]:
            self.assertEqual(self.native('initial', w, h, full, 0, 0).returncode, 2)



if __name__ == '__main__':
    unittest.main()
