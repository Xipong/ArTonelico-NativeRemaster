"""Native viewport sizing, raster percentages and initial window options."""
import subprocess

from native_fixture_build import NativeProgram, NativeTestCase, WARNINGS, native_case, run_native


class NativeContract(NativeTestCase):
    program = NativeProgram(('native/video_options_test.cpp',),
                            includes=('upstream/runtime/runtime/include', 'native'), flags=WARNINGS)
    test_native_percent_contracts = native_case(expect=('contracts PASS',))

    def native(self, *args):
        return tuple(map(int, run_native(self.executable, *args).stdout.split()))

    def test_drawable_shape_without_resolution_presets(self):
        for width, height in ((960, 720), (1280, 800), (1600, 1000), (1280, 720), (1680, 720), (1601, 991), (3440, 1440)):
            with self.subTest(width=width,height=height):
                self.assertEqual(self.native('drawable', width, height), (0,0,width,height))
        self.assertEqual(self.native('drawable', 1001, 777), (0,13,1001,750))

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
                self.assertEqual(self.native('fit', width, height, wide), expected)

    def test_native_initial_size_validation_and_fullscreen_cli_precedence(self):
        cases = [('-', '-', '-', 0, 0, (960, 720, 0)), ('-', '-', '-', 1, 0, (1280, 720, 0)),
                 ('3840', '2160', '1', 0, 0, (3840, 2160, 1)),
                 ('1920', '1080', '0', 0, 1, (1920, 1080, 1)),
                 ('2147483647', '1', '0', 0, 0, (2147483647, 1, 0))]
        for w, h, full, wide, cli, expected in cases:
            self.assertEqual(self.native('initial', w, h, full, wide, cli), expected)
        for w, h, full in [('1920', '-', '-'), ('-', '1080', '-'), ('', '1080', '-'),
                           ('2147483648', '1080', '-'), ('0', '1080', '-'), ('+1920', '1080', '-'),
                           ('1920', '1080', ''), ('1920', '1080', 'true')]:
            result = subprocess.run([self.executable, 'initial', w, h, full, '0', '0'], timeout=10)
            self.assertEqual(result.returncode, 2)
