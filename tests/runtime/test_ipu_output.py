"""Guest MMIO and FIFO conversion, including starvation mid-macroblock."""
from native_fixture_build import runtime_core, NativeProgram, SECTIONS


test_csc_pixels_and_command_completion = NativeProgram(
    ('tests/runtime/ipu_output.cpp', runtime_core() / 'runtime/src/ee/memory.cpp', 'upstream/runtime/core/runtime/src/ipu/ipu.cpp', runtime_core() / 'runtime/src/ipu/idct.cpp'),
    includes=('native', 'upstream/runtime/runtime/include', 'upstream/runtime/runtime/src'),
    flags=('-O2', *SECTIONS),
    link=('-Wl,--gc-sections',),
).test()
