"""A room retains exact camera-aperture proofs across recorded pictures."""
from native_fixture_build import NativeProgram, WARNINGS


test_room_aperture_lifetime_and_work = NativeProgram(
    ('tests/rendering/geometry/room_visibility_cpu.cpp',),
    includes=('upstream/runtime/runtime/include', 'upstream/runtime/host'),
    flags=('-O2', '-pthread', '-ffp-contract=off', *WARNINGS),
    sanitize_env='AT1_UI_SANITIZE',
).test(timeout=30)
