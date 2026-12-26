"""Exercise the normal optional note entry point with renderer device failures."""
from native_fixture_build import NativeProgram

RUNTIME = 'upstream/runtime/runtime'
ENGINE = 'upstream/runtime/engine'
GPU = f'{RUNTIME}/src/render/gpu'

test_optional_overlay = NativeProgram(
    sources=('tests/rendering/presentation/optional_overlay_cpu.cpp', f'{GPU}/display/window_ui.cpp'),
    includes=(GPU, f'{RUNTIME}/src', f'{RUNTIME}/include', f'{ENGINE}/include',
              f'{ENGINE}/vulkan/include', 'native'),
    flags=('-O1', '-Wno-attributes', '-ffunction-sections', '-fdata-sections'),
    link=('-Wl,--gc-sections',),
).test(expect=('Optional notice upload, allocation, extent, device-loss distinction and recovery verified',))
