"""Native source image/surface producer and consumer contract on real headless Linux Vulkan.

Set AT1_LINUX_VULKAN_ROOT to the pinned SDK; run pytest via agent-storage.
"""
from concurrent.futures import ThreadPoolExecutor
import hashlib
import os
import re
from pathlib import Path
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[3]
RUNTIME = Path('upstream/runtime')
GPU = RUNTIME / 'runtime/src/render/gpu'
SHADERS = {
    'kNativeCanvasShader': 'native_canvas.wgsl',
    'kHwShader': 'hwdraw.wgsl',
    'kBlitShader': 'blit.wgsl',
    'kWindowUiShader': 'window_ui.wgsl',
}


@pytest.fixture(scope='module')
def native_runtime(tmp_path_factory):
    sdk = os.environ.get('AT1_LINUX_VULKAN_ROOT')
    if sys.platform != 'linux' or not sdk:
        pytest.skip('set AT1_LINUX_VULKAN_ROOT to the pinned Linux Vulkan SDK')
    sdk = Path(os.environ['AT1_LINUX_VULKAN_ROOT']).resolve(strict=True)
    lib = (sdk / 'lib/libat1_vulkan_hal.so').resolve(strict=True)
    obj = tmp_path_factory.mktemp('native-resource-runtime')
    bound = obj / 'bound'
    test_dir = Path('tests')
    inputs = [test_dir / 'native_resource_runtime_vulkan.cpp', test_dir / 'native_vulkan_boundaries.cpp', test_dir / 'rendering/materials/native_pabe_pixels.inc', test_dir / 'rendering/resources/retail_screen_draw_wire.hpp']
    for directory in (RUNTIME / 'runtime/src', RUNTIME / 'runtime/include', RUNTIME / 'engine', RUNTIME / 'host', Path('native')):
        inputs.extend(p.relative_to(ROOT) for p in (ROOT / directory).rglob('*')
                      if p.suffix in ('.cpp', '.h', '.hpp', '.inc', '.wgsl') and p.is_file())
    snapshot = {p: (ROOT / p).read_bytes() for p in sorted(inputs)}
    assert all((ROOT / p).read_bytes() == data for p, data in snapshot.items()), 'sources changed during snapshot'
    for path, data in snapshot.items():
        local = bound / path
        local.parent.mkdir(parents=True, exist_ok=True)
        local.write_bytes(data)
    key_sources = ('gpu.cpp', 'hwdraw.cpp', 'native_image_ingress.inc', 'native_canvas.wgsl')
    print('native runtime source SHA256:', *(f'{name}={hashlib.sha256(snapshot[GPU / name]).hexdigest()}'
          for name in key_sources), flush=True)

    # Compile the actual renderer and native source material owner together.
    # Only unrelated host/EE scheduling and window boundaries are supplied here.
    shaders = obj / 'shaders.cpp'
    shaders.write_text('\n'.join(f'extern const char {symbol}[]=R"AT1({snapshot[GPU / name].decode()})AT1";'
                                 for symbol, name in SHADERS.items()))
    bounds = obj / 'boundaries.cpp'
    # renderer.cpp below owns the source frame; do not also supply the renderer-only stub.
    bounds.write_text('#define AT1_NATIVE_VULKAN_WITH_RENDERER\n' + snapshot[test_dir / 'native_vulkan_boundaries.cpp'].decode()
                      + '\nnamespace ps2 { unsigned video_options(){return 0;} namespace hitch { double thread_cpu_ms(){return 0;} } }\n')
    engine = bound / RUNTIME / 'engine'
    runtime = bound / RUNTIME / 'runtime'
    sources = [bound / inputs[0], bounds, shaders, runtime / 'src/render/renderer.cpp', runtime / 'src/graphics_sync.cpp',
               *(bound / GPU / f'{name}.cpp' for name in ('hwdraw', 'at1_hd_textures', 'authored_painter')),
               *(engine / f'{name}.cpp' for name in ('vulkan_scene', 'material_pipeline', 'texture_resource_manager',
                                                     'vulkan_effect', 'scene_renderer', 'hse_geometry', 'scene_motion', 'vulkan_scene_playback', 'motion_presenter'))]
    cxx = os.environ.get('CXX', 'clang++')
    flags = ['-std=c++20', '-DPS2_GPU', '-O0', '-ffp-contract=off', '-ffunction-sections', '-fdata-sections', '-pthread',
             *['-I' + str(p) for p in (runtime / 'src', runtime / 'include', engine / 'include', bound / 'native', sdk / 'include')]]

    def compile_one(src):
        target = obj / (src.stem + '.o')
        subprocess.run([cxx, *flags, '-c', src, '-o', target], check=True, timeout=150)
        return target

    with ThreadPoolExecutor(4) as pool:
        objects = list(pool.map(compile_one, sources))
    binary = obj / 'native-resource-runtime'
    subprocess.run([cxx, *objects, '-Wl,--gc-sections', '-pthread', lib, '-Wl,-rpath,' + str(lib.parent), '-o', binary],
                   check=True, timeout=90)
    return binary


@pytest.mark.parametrize('scale', (1, 2))
@pytest.mark.parametrize('case', ('formats', 'palettes', 'lifetime', 'palette-lifetime', 'surfaces', 'checkpoint', 'required-owner', 'pabe', 'offscreen'))
def test_native_resource_pixels(native_runtime, tmp_path, scale, case):
    runtime = tmp_path / 'runtime'
    runtime.mkdir(mode=0o700)
    env = {k: v for k, v in os.environ.items() if not k.startswith(('PS2_', 'AT1_'))}
    env.update(PS2_GPU_BACKEND='vulkan', AT1_TEST_SOFTWARE_ADAPTER='1', PS2_SCALE=str(scale),
               PS2_GPU_SUBMIT_THREAD='0', PS2_TILE_THREAD='0', XDG_RUNTIME_DIR=str(runtime),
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
    env.update(PS2_GPU_BACKEND='vulkan', AT1_TEST_SOFTWARE_ADAPTER='1', PS2_SCALE='1',
               PS2_GPU_SUBMIT_THREAD='0', PS2_TILE_THREAD='0', XDG_RUNTIME_DIR=str(runtime),
               XDG_CACHE_HOME=str(tmp_path / 'cache'))
    result = subprocess.run([native_runtime, 'retail-quads', source_draws], env=env,
                            capture_output=True, text=True, timeout=120)
    log = result.stdout + result.stderr
    assert result.returncode == 0 and 'PASS retail-quads' in log and 'Validation Error' not in log, log
