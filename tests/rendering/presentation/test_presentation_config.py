from native_fixture_build import NativeProgram, WARNINGS


test_real_presentation_config = NativeProgram(
    ('tests/rendering/presentation/presentation_config_cpu.cpp',),
    includes=('native',),
    flags=(*WARNINGS, '-fsanitize=undefined', '-fno-sanitize-recover=all'),
    timeout=120,
).test(args=lambda work: (work / 'player.ini',), timeout=15)
