"""A shared render-time camera keeps rigid rotations and exact source endpoints."""
from native_fixture_build import NativeProgram, WARNINGS


test_scene_camera_math = NativeProgram(
    ('tests/rendering/geometry/scene_camera_math.cpp',),
    includes=('upstream/runtime/runtime/include',),
    flags=('-O2', *WARNINGS, '-ffp-contract=off', '-fsanitize=undefined', '-fno-sanitize-recover=all'),
    timeout=45,
).test(timeout=10)
