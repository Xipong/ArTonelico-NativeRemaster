"""Guest non-saturating halfword multiplication and accumulator wrap."""
from native_fixture_build import NativeProgram

test_guest_halfword_accumulator = NativeProgram(
    ('tests/runtime/mmi_wrap_cpu.cpp',),
    includes=('upstream/runtime/runtime/include',),
    flags=('-O1', '-fsanitize=undefined', '-fno-sanitize-recover=all'),
).test()
