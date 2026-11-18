"""Run via agent-storage; stdlib unittest + an existing C++17 compiler only."""
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('video_options', ROOT / 'tools/video_options.py')
video = importlib.util.module_from_spec(spec)
spec.loader.exec_module(video)


class VideoOptions(unittest.TestCase):
    def test_exact_presets_and_aliases(self):
        for name, expected in [('FHD', (1920, 1080)), ('FullHD', (1920, 1080)), ('1080p', (1920, 1080)),
                               ('QHD', (2560, 1440)), ('2K', (2560, 1440)), ('1440p', (2560, 1440)),
                               ('4K', (3840, 2160)), ('UHD', (3840, 2160)), ('2160p', (3840, 2160))]:
            with self.subTest(name=name):
                self.assertEqual(video.resolution(name), expected)

    def test_custom_beyond_4k_and_nonstandard_aspects(self):
        for name, expected in [('5120x2880', (5120, 2880)), ('7680X4320', (7680, 4320)),
                               ('3440x1440', (3440, 1440)), ('1001x777', (1001, 777)),
                               ('1x1', (1, 1)), ('2147483647x1', (2147483647, 1))]:
            self.assertEqual(video.resolution(name), expected)

    def test_invalid_dimensions_are_not_clamped(self):
        for name in ['', '1920', '1920x', 'x1080', '0x1080', '-1x1080', '+1920x1080',
                     '1920x1080junk', '1920 x 1080', '1920x1080x2', '1.0x1080', '2147483648x1',
                     '١٩٢٠x1080', '1920×1080', ' 4K', '4K ', '9' * 5000 + 'x1']:
            with self.subTest(name=name[:50]):
                with self.assertRaises(ValueError):
                    video.resolution(name)

    def test_letterbox_presets_do_not_force_widescreen(self):
        for name, expected in [('FHD', (240, 0, 1440, 1080)), ('QHD', (320, 0, 1920, 1440)),
                               ('4K', (480, 0, 2880, 2160))]:
            w, h = video.resolution(name)
            self.assertEqual(tuple(video.viewport(w, h).values()), expected)
            self.assertEqual(tuple(video.viewport(w, h, '16:9').values()), (0, 0, w, h))
        self.assertEqual(tuple(video.viewport(1080, 1920).values()), (0, 555, 1080, 810))
        self.assertEqual(tuple(video.viewport(3440, 1440, '16:9').values()), (440, 0, 2560, 1440))

    def test_output_and_internal_scale_are_independent(self):
        for scale in range(1, 7):
            result = video.settings(3840, 2160, scale, False, '4:3')
            self.assertEqual(result['environment']['PS2_WINDOW_WIDTH'], '3840')
            self.assertEqual(result['internal_scale'], scale)
            self.assertFalse(result['device_bounds_checked'])
            self.assertEqual(result['native_args'], ['--window'])
        result = video.settings(1920, 1080, 1, True, '16:9')
        self.assertEqual(result['environment']['PS2_FULLSCREEN'], '1')
        self.assertEqual(result['native_args'], ['--window', '--widescreen'])

    def test_environment_pair_precedence_and_strict_booleans(self):
        self.assertEqual(video.environment_settings({}), (960, 720, 1, False))
        self.assertEqual(video.environment_settings({}, True), (1280, 720, 1, False))
        self.assertEqual(video.environment_settings({'PS2_WINDOW_WIDTH': '3840', 'PS2_WINDOW_HEIGHT': '2160',
                                                   'PS2_SCALE': '6', 'PS2_FULLSCREEN': '1'}), (3840, 2160, 6, True))
        for env in [{'PS2_WINDOW_WIDTH': '1920'}, {'PS2_WINDOW_HEIGHT': '1080'},
                    {'PS2_WINDOW_WIDTH': '', 'PS2_WINDOW_HEIGHT': '1080'},
                    {'PS2_FULLSCREEN': ''}, {'PS2_FULLSCREEN': 'true'}, {'PS2_FULLSCREEN': '2'},
                    {'PS2_SCALE': '7'}, {'PS2_SCALE': '-1'}, {'PS2_SCALE': ''}, {'PS2_SCALE': '4x'},
                    {'PS2_SCALE': ' 4'}, {'PS2_SCALE': '0'}]:
            with self.subTest(env=env):
                with self.assertRaises(ValueError):
                    video.environment_settings(env)

    def test_resource_bounds_include_both_fields_and_exact_boundary(self):
        self.assertEqual(video.resources(6), {'vram_bytes': 150994944, 'scratch_bytes': 301989888,
                                             'readback_bytes': 150994944})
        self.assertEqual(video.supported_scale(128 * video.MIB, 1024 * video.MIB), 4)
        self.assertEqual(video.supported_scale(256 * video.MIB, 1024 * video.MIB), 5)
        self.assertEqual(video.supported_scale(288 * video.MIB, 288 * video.MIB), 6)
        self.assertEqual(video.supported_scale(288 * video.MIB, 288 * video.MIB - 1), 5)
        self.assertEqual(video.supported_scale(288 * video.MIB - 1, 1024 * video.MIB), 5)
        for bad in [0, 7, -1, True, 6.0, 2147483647]:
            with self.assertRaises(ValueError):
                video.resources(bad)
        with self.assertRaisesRegex(ValueError, 'no automatic fallback'):
            video.settings(3840, 2160, 6, False, '4:3', 256 * video.MIB, 1024 * video.MIB)
        with self.assertRaisesRegex(ValueError, 'both'):
            video.settings(3840, 2160, 6, False, '4:3', 1024 * video.MIB)

    def test_cli_is_usable_and_errors_have_no_partial_output(self):
        command = [sys.executable, str(ROOT / 'tools/video_options.py')]
        result = subprocess.run(command + ['--resolution', '4K', '--scale', '6', '--fullscreen'], text=True, capture_output=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        output = json.loads(result.stdout)
        self.assertEqual(output['environment']['PS2_WINDOW_HEIGHT'], '2160')
        for format_, first in [('sh', 'export PS2_WINDOW_WIDTH=1920'),
                               ('cmd', 'set "PS2_WINDOW_WIDTH=1920"'),
                               ('powershell', "$env:PS2_WINDOW_WIDTH='1920'")]:
            result = subprocess.run(command + ['--resolution', 'FHD', '--format', format_], text=True, capture_output=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(result.stdout.splitlines()[0], first)
        for args in [['--scale', '7'], ['--scale', ''], ['--resolution', ''], ['--resolution', '0x1080'],
                     ['--scale', '6', '--storage-binding-bytes', str(128 * video.MIB), '--max-buffer-bytes', str(1024 * video.MIB)],
                     ['--from-env', '--resolution', 'FHD']]:
            result = subprocess.run(command + args, text=True, capture_output=True)
            self.assertEqual(result.returncode, 2, result.stderr)
            self.assertEqual(result.stdout, '')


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

    def test_native_bounded_resource_and_cycle_contracts(self):
        result = self.native()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('contracts PASS', result.stdout)
        for storage, buffer in [(0, 0), (128 * video.MIB, 1024 * video.MIB), (256 * video.MIB, 1024 * video.MIB),
                                (288 * video.MIB, 288 * video.MIB), (288 * video.MIB - 1, 1024 * video.MIB),
                                (288 * video.MIB, 288 * video.MIB - 1), (2**64 - 1, 2**64 - 1)]:
            result = self.native('bounds', storage, buffer)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(int(result.stdout), video.supported_scale(storage, buffer))

    def test_current_runtime_executes_the_project_contract(self):
        live = ROOT / 'upstream/runtime/runtime/include/ps2/native_video.hpp'
        self.assertEqual(live.read_bytes(), (ROOT / 'native/video_options.hpp').read_bytes())

    def test_native_aspect_matches_validated_presets_and_extremes(self):
        for width, height in [*video.PRESETS.values(), (5120, 2880), (7680, 4320), (3440, 1440),
                              (1001, 777), (1080, 1920), (1, 1), (1, 2147483647), (2147483647, 1),
                              (2147483647, 2147483647)]:
            for wide, aspect in [(0, '4:3'), (1, '16:9')]:
                result = self.native('fit', width, height, wide)
                self.assertEqual(result.returncode, 0, result.stderr)
                actual = tuple(map(int, result.stdout.split()))
                self.assertEqual(actual, tuple(video.viewport(width, height, aspect).values()))
                x, y, w, h = actual
                self.assertGreaterEqual(x, 0)
                self.assertGreaterEqual(y, 0)
                self.assertLessEqual(x + w, width)
                self.assertLessEqual(y + h, height)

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

    def test_native_scale_strictness_matches_environment_validation(self):
        for text in ['1', '2', '3', '4', '5', '6', '006', '0', '7', '-1', '4x', '4.0', '', ' 4', '٤', '9' * 300]:
            result = self.native('scale', text)
            try:
                expected = video.decimal(text, 6, 'scale')
            except ValueError:
                self.assertEqual(result.returncode, 2, text)
            else:
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(int(result.stdout), expected)

    def test_patch_embeds_the_exact_historical_helper_and_applies(self):
        # Override this explicit fixture path when testing on another workstation.
        runtime = Path(os.environ.get('PS2_RUNTIME_SOURCE', '/home/xipong/agent-work-main/toolchains/ps2-native-recomp'))
        patch = ROOT / 'patches/native-resolution.patch'
        revision = '5d1ebbcf133cb3c31df75a294dbe38e30734c1ce'
        paths = ['host/window.cpp', 'host/keymap.cpp', 'host/keymap.hpp', 'host/quickmenu.cpp',
                 'runtime/src/gs/gs.cpp', 'runtime/src/gs/gpu/gpu.cpp']
        tree = self.directory / 'patch-tree'
        tree.mkdir()
        for path in paths:
            target = tree / path
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(subprocess.check_output(['git', '-C', str(runtime), 'show', revision + ':' + path]))
        subprocess.run(['git', 'init', '-q', str(tree)], check=True)
        subprocess.run(['git', '-C', str(tree), 'apply', '--check', str(patch)], check=True)
        subprocess.run(['git', '-C', str(tree), 'apply', str(patch)], check=True)
        # The standalone resolution patch is a pinned historical artifact, not
        # the producer of the current vendored runtime helper.
        historical_helper = (tree / 'runtime/include/ps2/native_video.hpp').read_bytes()
        self.assertEqual(hashlib.sha256(historical_helper).hexdigest(),
                         'a76eabdc6198a5ea719ef28847d3a39ba9c6f1f347926c981925e336886a3515')
        subprocess.run(['git', '-C', str(tree), 'diff', '--check'], check=True)
        # Consumer coherence checks complement executable helper tests, not native/GPU acceptance.
        window = (tree / 'host/window.cpp').read_text()
        self.assertIn('native_video::cycle_scale(g_scale_next, step)', window)
        self.assertIn('g_scale_locked = std::getenv("PS2_SCALE") != nullptr', window)
        self.assertEqual(window.count('const auto fitted = ps2::native_video::fit('), 2)
        gpu = (tree / 'runtime/src/gs/gpu/gpu.cpp').read_text()
        self.assertEqual(gpu.count('const auto rect = native_video::fit('), 3)
        self.assertIn('native_video::supports_scale(requested_scale', gpu)
        self.assertNotIn('std::atoi(scale)', gpu)
        self.assertIn('native_video::scale(v.c_str(), parsed)', (tree / 'host/keymap.cpp').read_text())
        self.assertIn('Internal scale:', (tree / 'host/quickmenu.cpp').read_text())
        sdl = Path(os.environ.get('SDL2_INCLUDE_DIR', '/home/xipong/agent-work-main/toolchains/ps2-native-deps/windows-x64/sdl2/include/SDL2'))
        self.assertTrue((sdl / 'SDL.h').is_file(), 'existing SDL2 headers are required; set SDL2_INCLUDE_DIR')
        compiler = shlex.split(os.environ.get('CXX') or shutil.which('c++') or '')
        parser_probe = self.directory / 'production-keymap'
        subprocess.run(compiler + ['-std=c++17', '-Wall', '-Wextra', '-Werror',
                                   '-I' + str(tree / 'host'), '-I' + str(tree / 'runtime/include'),
                                   '-I' + str(runtime / 'runtime/include'), '-I' + str(sdl),
                                   str(ROOT / 'native/video_keymap_test.cpp'), str(tree / 'host/keymap.cpp'),
                                   '-o', str(parser_probe)], check=True)
        result = subprocess.run([str(parser_probe)], text=True, capture_output=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('production keymap scale roundtrips PASS', result.stdout)


if __name__ == '__main__':
    unittest.main()
