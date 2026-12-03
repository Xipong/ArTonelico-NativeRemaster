"""Exercise native motion handoff on the actual PLAYER/host owners.

The scene raster and Vulkan API are controlled boundaries; source deadlines,
MotionPresenter, indexed completion, display admission and ACKs are production
code. Pixel equivalence is covered separately by the Vulkan scene fixtures.
"""
import pytest

import test_gpu_present_ack as presentation


@pytest.fixture(scope='module')
def runtime_motion(tmp_path_factory):
    out = tmp_path_factory.mktemp('runtime-motion')
    source = (presentation.RUNTIME / 'runtime/src/render/gpu/gpu.cpp').read_text()
    scoped = presentation.presentation_scopes(source)
    return presentation.compile_presentation_fixture(scoped, out, 'runtime-motion')


@pytest.mark.parametrize('mode', (0, 1, 2))
@pytest.mark.parametrize('case', presentation.RUNTIME_MOTION_CASES)
def test_runtime_scene_motion(runtime_motion, mode, case):
    result = presentation.run_presentation_case(runtime_motion, mode, 'runtime-motion', case)
    assert result.returncode == 0, result.stdout + result.stderr
    assert f'native runtime motion {case}: PASS' in result.stdout
