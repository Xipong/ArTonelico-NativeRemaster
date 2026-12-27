from native_fixture_build import NativeProgram, SECTIONS, runtime_core


test_iop_masked_delivery = NativeProgram(
    ('tests/runtime/iop_event_delivery.cpp', 'upstream/runtime/runtime/src/iop/kernel.cpp'),
    includes=('upstream/runtime/runtime/src', 'upstream/runtime/runtime/include'),
    flags=('-O2', *SECTIONS),
    link=('-Wl,--gc-sections',),
).test(timeout=10)


test_iop_masked_cpu = NativeProgram(
    ('tests/runtime/iop_masked_cpu.cpp', 'upstream/runtime/runtime/src/iop/kernel.cpp',
     runtime_core() / 'runtime/src/iop/cpu.cpp'),
    includes=('upstream/runtime/runtime/src', 'upstream/runtime/runtime/include'),
    flags=('-O2', *SECTIONS),
    link=('-Wl,--gc-sections',),
).test(timeout=10)


test_sif_observes_only_its_ee_ranges = NativeProgram(
    ('tests/runtime/iop_sif_observation.cpp',),
    includes=('upstream/runtime/runtime/src', 'upstream/runtime/runtime/include', 'upstream/runtime/engine/include', 'native'),
    flags=('-O2', *SECTIONS),
    link=('-Wl,--gc-sections',),
    timeout=90,
).test(timeout=10)
