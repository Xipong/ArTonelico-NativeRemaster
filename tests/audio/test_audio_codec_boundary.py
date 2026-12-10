"""Compare sequential and restored ADX playback, including a mid-stream read failure."""
from native_fixture_build import NativeProgram, WARNINGS


test_seek_and_render_preserve_decoded_samples_on_error = NativeProgram(
    ('tests/audio/audio_codec_cpu.cpp', 'upstream/runtime/runtime/src/iop/native_adx.cpp'),
    includes=('native', 'upstream/runtime/runtime/src/iop'),
    flags=('-O2', *WARNINGS),
    compiler='g++',
    sanitize_env='AT1_AUDIO_CODEC_SANITIZE',
).test()
