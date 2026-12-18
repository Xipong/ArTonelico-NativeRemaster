"""Exercise widescreen observations with the production binding and original ELF."""
import os

from native_fixture_build import NativeProgram, ROOT, SECTIONS, WARNINGS
from rendering.geometry.geometry_probe import HERE, INCLUDES, WIDESCREEN


test_binding_and_projection_observations_never_mutate_source = NativeProgram(
    (WIDESCREEN, HERE / 'widescreen_observation_cpu.cpp'), INCLUDES,
    ('-O1', *WARNINGS, *SECTIONS, '-Wl,--gc-sections'),
).test(args=lambda _: (os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'),),
       expect=('PASS read-only binding, 4096 observer cases',))
