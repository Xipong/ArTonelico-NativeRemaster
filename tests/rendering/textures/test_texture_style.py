"""Real Consumer admission: per-image profile binding, no original game files."""
from native_fixture_build import NativeProgram, ROOT, WARNINGS

GPU = ROOT / 'upstream/runtime/runtime/src/render/gpu'

test_content_bound_profile = NativeProgram(
    ('tests/rendering/textures/native_texture_style.cpp', GPU / 'at1_hd_textures.cpp'),
    includes=(GPU, 'native', 'src'), flags=('-O1', '-g', *WARNINGS, '-pthread'),
    compiler='g++', compiler_env=None, sanitize_env='AT1_HD_SANITIZE', timeout=None,
).test(args=lambda tmp: (tmp / 'fixtures',), timeout=None)
