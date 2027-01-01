"""Compare sequential and restored ADX playback, including a mid-stream read failure."""
from native_fixture_build import NativeProgram, WARNINGS, runtime_core


test_seek_and_render_preserve_decoded_samples_on_error = NativeProgram(
    (runtime_core() / 'tests/native_adx_stream.cpp', runtime_core() / 'runtime/src/iop/native_adx.cpp'),
    includes=('native', 'upstream/runtime/runtime/src/iop'),
    flags=('-O2', *WARNINGS),
    compiler='g++',
    sanitize_env='AT1_AUDIO_CODEC_SANITIZE',
).test()
