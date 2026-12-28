"""Actual EE MMIO, DMA, VIF and graphics boundary without a renderer."""
from native_fixture_build import runtime_core, NativeProgram, SECTIONS, SANITIZERS


test_ee_graphics_boundary = NativeProgram(
    ('tests/runtime/graphics_sync_cpu.cpp', 'upstream/runtime/runtime/src/dmac.cpp', 'upstream/runtime/runtime/src/vif.cpp', runtime_core() / 'runtime/src/ee/hw.cpp',
     runtime_core() / 'runtime/src/ee_interrupts.cpp', 'upstream/runtime/runtime/src/graphics_sync.cpp'),
    includes=('native', 'upstream/runtime/runtime/include', 'upstream/runtime/runtime/src', 'upstream/runtime/engine/include'),
    flags=('-O1', '-g', *SECTIONS, '-pthread', *SANITIZERS),
    compiler='g++',
    link=('-Wl,--gc-sections',),
).test(environment=(('ASAN_OPTIONS', 'detect_leaks=0:halt_on_error=1'),), expect=('owned source writes PASS',))
