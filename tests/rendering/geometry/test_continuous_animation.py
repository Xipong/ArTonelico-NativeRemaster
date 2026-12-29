"""Authored curves at nonintegral visual times, independent of EE frequency."""
from native_fixture_build import NativeProgram, WARNINGS, run_native


ANIMATION = NativeProgram(
    ('tests/rendering/geometry/continuous_animation_cpu.cpp',),
    includes=('native', 'upstream/runtime/runtime/include', 'upstream/runtime/engine/include'),
    flags=('-mavx2', '-pthread', '-O2', *WARNINGS, '-Wno-misleading-indentation'),
    compiler='g++',
    compiler_env='AT1_VISIBILITY_CXX',
)


test_hse_field_and_battle_motion = NativeProgram(
    ('tests/rendering/geometry/hse_motion_cpu.cpp',),
    includes=ANIMATION.includes, flags=ANIMATION.flags,
    compiler=ANIMATION.compiler, compiler_env=ANIMATION.compiler_env,
).test(environment={'AT1_ACCENTED_ANIMATION': '1'}, expect=('PASS HSE field and battle motion',))


def test_authored_animation_at_arbitrary_output_rates(tmp_path):
    binary = ANIMATION.build(tmp_path / 'native-case')
    # The presentation policy is latched once per process.
    setting = 'AT1_ACCENTED_ANIMATION'
    for environment, expected in (({}, 'on'), ({setting: '0'}, 'off'), ({setting: '1'}, 'on')):
        run_native(binary, environment=environment, drop_prefixes=(setting,),
                   expect=(f'animation transitions {expected}',), timeout=60)
