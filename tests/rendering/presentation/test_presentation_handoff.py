"""Exercise source, render receipt and presented-history consumers without retail data."""
from native_fixture_build import NativeProgram, WARNINGS, SANITIZERS


test_scene_handoff_rejects_stale_frames = NativeProgram(
    ('tests/rendering/presentation/presentation_handoff.cpp',),
    includes=('native', 'upstream/runtime/host'),
    flags=(*WARNINGS, '-pthread', *SANITIZERS),
    timeout=60,
).test()
