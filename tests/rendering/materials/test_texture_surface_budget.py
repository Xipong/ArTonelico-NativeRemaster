"""The real effect attachment owner must obey its admitted working-set budget."""
from native_fixture_build import NativeProgram, runtime_core

ENGINE = runtime_core() / 'engine'
test_texture_surface_budget = NativeProgram(
    sources=('tests/rendering/materials/texture_surface_budget_cpu.cpp',
             f'{ENGINE}/texture_resource_manager.cpp'),
    includes=(f'{ENGINE}/include', f'{ENGINE}/vulkan/include'),
    flags=('-O2', '-Wall', '-Wextra', '-Werror', '-ffunction-sections', '-fdata-sections'),
    link=('-Wl,--gc-sections',),
).test(expect=('Compatible/inactive reuse, retain, refusal, retry and budget verified',))
