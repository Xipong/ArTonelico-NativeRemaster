"""Native source lifetimes, palette selection and observable decoded pixels."""
import pytest
from native_fixture_build import NativeProgram, WARNINGS, run_native


native_images = NativeProgram(
    ('tests/rendering/textures/native_image_resources_cpu.cpp',),
    includes=('upstream/runtime/runtime/src/render/gpu', 'upstream/runtime/runtime/include',
              'native', 'upstream/runtime/core/engine/vulkan/include'),
    flags=('-O2', *WARNINGS), sanitize_env='AT1_UI_SANITIZE', timeout=60,
).fixture()


@pytest.mark.parametrize("case", ["lifetime", "padding", "direct-colors", "palette-selection", "indexed-colors", "invalidity",
                                  "ordered-upload", "publication-receipts", "retire-batch"])
def test_native_image_result(native_images, case):
    run_native(native_images, case, expect=(f'PASS {case}',))
