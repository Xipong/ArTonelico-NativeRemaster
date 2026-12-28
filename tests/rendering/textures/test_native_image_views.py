"""A source publication changes only its dependent texture views and future draws."""
import pytest
from native_fixture_build import NativeProgram, WARNINGS, run_native


image_views = NativeProgram(
    ('tests/rendering/textures/native_image_views_cpu.cpp',),
    includes=('upstream/runtime/runtime/src/render/gpu', 'upstream/runtime/runtime/include',
              'native', 'upstream/runtime/core/engine/vulkan/include'),
    flags=('-O2', *WARNINGS), sanitize_env='AT1_UI_SANITIZE', timeout=60,
).fixture()


@pytest.mark.parametrize('case', ['unrelated-publications', 'palette-and-mips', 'interpretations',
                                'retirement-and-restore', 'reused-storage-lifetime'])
def test_native_image_views(image_views, case):
    run_native(image_views, case, expect=(f'PASS {case}',))
