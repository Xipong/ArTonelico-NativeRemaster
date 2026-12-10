"""Independent fixed-point oracle for the active final PCM mixer."""
from native_fixture_build import NativeProgram, WARNINGS


test_native_stereo_mixer = NativeProgram(
    ('tests/audio/native_stereo_mixer.cpp',),
    includes=('upstream/runtime/runtime/src',),
    flags=('-O2', *WARNINGS, '-fsanitize=undefined', '-fno-sanitize-recover=all'),
    timeout=90,
).test(expect=('100000 randomized wide sums',))
