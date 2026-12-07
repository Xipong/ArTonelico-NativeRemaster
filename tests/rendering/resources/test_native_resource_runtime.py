"""Native source image/surface producer and consumer contract on real headless Linux Vulkan.

Set AT1_LINUX_VULKAN_ROOT to the pinned SDK; run pytest via agent-storage.
"""
import os
from pathlib import Path
import subprocess
import sys

import pytest

from native_renderer_build import build_native_renderer


@pytest.fixture(scope='module')
def native_runtime(tmp_path_factory):
    sdk = os.environ.get('AT1_LINUX_VULKAN_ROOT')
    if sys.platform != 'linux' or not sdk:
        pytest.skip('set AT1_LINUX_VULKAN_ROOT to the pinned Linux Vulkan SDK')
    return build_native_renderer(Path(__file__).resolve().parents[3],
                                 tmp_path_factory.mktemp('native-resource-runtime'),
                                 'native_resource_runtime_vulkan.cpp', Path(sdk),
                                 ['-Wl,--wrap=at1VkEncoderBeginRenderPass'], with_queue=True)


@pytest.mark.parametrize('scale', (1, 2))
@pytest.mark.parametrize('case', ('formats', 'palettes', 'lifetime', 'palette-lifetime', 'surfaces', 'checkpoint', 'required-owner', 'pabe', 'offscreen', 'effect-grid', 'sorted-effect', 'queued-ui'))
def test_native_resource_pixels(native_runtime, tmp_path, scale, case):
    runtime = tmp_path / 'runtime'
    runtime.mkdir(mode=0o700)
    env = {k: v for k, v in os.environ.items() if not k.startswith(('PS2_', 'AT1_'))}
    env.update(AT1_TEST_SOFTWARE_ADAPTER='1', PS2_SCALE=str(scale),
               PS2_TILE_THREAD='0', XDG_RUNTIME_DIR=str(runtime),
               XDG_CACHE_HOME=str(tmp_path / 'cache'))
    result = subprocess.run([native_runtime, case], env=env, capture_output=True, text=True, timeout=120)
    log = result.stdout + result.stderr
    assert result.returncode == 0 and f'PASS {case}' in log and 'Validation Error' not in log, log


def test_retail_quad_source_material_pixels(native_runtime, wide_stage, tmp_path):
    from ui.test_native_ui_texture_source import run_retail_source_fixture
    source_draws = tmp_path / 'retail-quads.bin'
    run_retail_source_fixture(wide_stage, tmp_path, source_draws)
    runtime = tmp_path / 'runtime'
    runtime.mkdir(mode=0o700)
    env = {k: v for k, v in os.environ.items() if not k.startswith(('PS2_', 'AT1_'))}
    env.update(AT1_TEST_SOFTWARE_ADAPTER='1', PS2_SCALE='1',
               PS2_TILE_THREAD='0', XDG_RUNTIME_DIR=str(runtime),
               XDG_CACHE_HOME=str(tmp_path / 'cache'))
    result = subprocess.run([native_runtime, 'retail-quads', source_draws], env=env,
                            capture_output=True, text=True, timeout=120)
    log = result.stdout + result.stderr
    assert result.returncode == 0 and 'PASS retail-quads' in log and 'Validation Error' not in log, log
