"""Public GS GPU producer/consumer contract on real headless Linux WGPU.

Set AT1_LINUX_WGPU_ROOT to the pinned SDK; run pytest via agent-storage.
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
GPU = RUNTIME / 'runtime/src/gs/gpu'
SHADERS = {
    'kSourceMemoryShader': 'source_memory.wgsl',
    'kHwShader': 'hwdraw.wgsl',
    'kBlitShader': 'blit.wgsl',
    'kWindowUiShader': 'window_ui.wgsl',
}


@pytest.fixture(scope='module')
def native_runtime(tmp_path_factory):
    sdk = os.environ.get('AT1_LINUX_WGPU_ROOT')
    if sys.platform != 'linux' or not sdk:
        pytest.skip('set AT1_LINUX_WGPU_ROOT to the pinned Linux WGPU SDK')
    sdk = Path(os.environ['AT1_LINUX_WGPU_ROOT']).resolve(strict=True)
    lib = (sdk / 'lib/libat1_wgpu_hal.so').resolve(strict=True)
    obj = tmp_path_factory.mktemp('source-memory-runtime')
    bound = obj / 'bound'
    test_dir = Path('tests')
    inputs = [test_dir / 'native_source_memory_runtime_wgpu.cpp', test_dir / 'native_wgpu_boundaries.cpp',
              test_dir / 'rendering/materials/native_pabe_pixels.inc',
              test_dir / 'rendering/textures/native_image_resource_pixels.inc',
              test_dir / 'rendering/textures/native_image_identity_pixels.inc',
              test_dir / 'rendering/presentation/native_surface_material_pixels.inc']
    for directory in (RUNTIME / 'runtime/src', RUNTIME / 'runtime/include', RUNTIME / 'engine', RUNTIME / 'host', Path('native')):
        inputs.extend(p.relative_to(ROOT) for p in (ROOT / directory).rglob('*')
                      if p.suffix in ('.cpp', '.h', '.hpp', '.inc', '.wgsl') and p.is_file())
    snapshot = {p: (ROOT / p).read_bytes() for p in sorted(inputs)}
    assert all((ROOT / p).read_bytes() == data for p, data in snapshot.items()), 'sources changed during snapshot'
    for path, data in snapshot.items():
        local = bound / path
        local.parent.mkdir(parents=True, exist_ok=True)
        local.write_bytes(data)
    key_sources = ('gpu.cpp', 'hwdraw.cpp', 'native_memory_bridge.hpp', 'source_memory.wgsl')
    print('offscreen source SHA256:', *(f'{name}={hashlib.sha256(snapshot[GPU / name]).hexdigest()}'
          for name in key_sources), flush=True)

    # Same shader symbols as the CMake embed. Only the unrelated host/EE
    # boundaries are stubbed; the renderer and GS address tables compile whole.
    shaders = obj / 'shaders.cpp'
    shaders.write_text('\n'.join(f'extern const char {symbol}[]=R"AT1({snapshot[GPU / name].decode()})AT1";'
                                 for symbol, name in SHADERS.items()))
    bounds = obj / 'boundaries.cpp'
    # gs.cpp below owns the source frame; do not also supply the renderer-only stub.
    bounds.write_text('#define AT1_NATIVE_WGPU_WITH_GS\n#define AT1_NATIVE_WGPU_WITH_GIF\n' + snapshot[test_dir / 'native_wgpu_boundaries.cpp'].decode()
                      + '\nnamespace ps2 { unsigned video_options(){return 0;} namespace hitch { double thread_cpu_ms(){return 0;} } }\n')
    # The table builder is internal to gs.cpp. Run it, but don't start the
    # unrelated EE/GS scheduler or initialize the renderer twice through gs::init.
    memory = obj / 'memory.cpp'
    memory.write_text('#include "gs/gs.cpp"\nnamespace ps2::gs { void fixture_build_tables() { build_tables(); } }\n')
    engine = bound / RUNTIME / 'engine'
    runtime = bound / RUNTIME / 'runtime'
    sources = [bound / inputs[0], bounds, shaders, memory, runtime / 'src/gs/gif.cpp',
               *(bound / GPU / f'{name}.cpp' for name in ('hwdraw', 'hwstat', 'at1_hd_textures', 'authored_painter')),
               *(engine / f'{name}.cpp' for name in ('wgpu_scene', 'material_pipeline', 'texture_resource_manager',
                                                     'wgpu_effect', 'scene_renderer', 'hse_geometry', 'scene_motion', 'wgpu_scene_playback', 'motion_presenter'))]
    cxx = os.environ.get('CXX', 'clang++')
    flags = ['-std=c++20', '-DPS2_GPU', '-O0', '-ffp-contract=off', '-ffunction-sections', '-fdata-sections', '-pthread',
             *['-I' + str(p) for p in (runtime / 'src', runtime / 'include', engine / 'include', bound / 'native', sdk / 'include')]]

    def compile_one(src):
        target = obj / (src.stem + '.o')
        subprocess.run([cxx, *flags, '-c', src, '-o', target], check=True, timeout=150)
        return target

    with ThreadPoolExecutor(4) as pool:
        objects = list(pool.map(compile_one, sources))
    binary = obj / 'source-memory-runtime'
    subprocess.run([cxx, *objects, '-Wl,--gc-sections', '-Wl,--wrap=at1HalEncoderBeginComputePass',
                    '-Wl,--wrap=at1HalComputePassDispatchWorkgroups', '-Wl,--wrap=at1HalEncoderCopyTextureToTexture',
                    '-Wl,--wrap=at1HalDeviceCreateTexture', '-Wl,--wrap=at1HalTextureRelease',
                    '-Wl,--wrap=at1HalTextureViewRelease', '-pthread', lib, '-Wl,-rpath,' + str(lib.parent), '-o', binary],
                   check=True, timeout=90)
    return binary


@pytest.mark.parametrize('boundary', ('clean', 'world', 'alias', 'partial', 'wrap', 'middle', 'nibble'))
def test_packed_clut_front(native_runtime, tmp_path, boundary):
    runtime = tmp_path / 'runtime'
    runtime.mkdir(mode=0o700)
    env = {k: v for k, v in os.environ.items() if not k.startswith(('PS2_', 'AT1_'))}
    env.update(PS2_GPU_BACKEND='vulkan', PS2_GPU_FALLBACK='1', PS2_SCALE='1', PS2_TILE_THREAD='0',
               PS2_GPU_SUBMIT_THREAD='1', AT1_RENDER_TAIL_TRACE='1:1', AT1_GPU_FRONTIER_TRACE='1:1',
               XDG_RUNTIME_DIR=str(runtime), XDG_CACHE_HOME=str(tmp_path / 'cache'))
    case = 'packed-clut-front-' + boundary
    summaries = []
    for joined in (0, 1):
        run_env = env if joined else env | {'AT1_PACKED_CLUT_SCENE_QA': '0'}
        result = subprocess.run([native_runtime, case], env=run_env,
                                capture_output=True, text=True, timeout=120)
        log = result.stdout + result.stderr
        assert result.returncode == 0 and f'PASS {case}' in log and 'Validation Error' not in log, log
        summary = re.search(rf'packed CLUT boundary={boundary} .*?hash=([0-9a-f]{{16}})', log)
        assert summary, log
        summaries.append(summary[1])
    assert summaries[0] == summaries[1], 'recording options changed final palette pixels'
    if boundary in ('middle', 'nibble'):
        scalar = subprocess.run([native_runtime, case], env=env | {'AT1_PACKED_CLUT_FRONT_QA': '0'},
                                capture_output=True, text=True, timeout=120)
        assert scalar.returncode == 0, scalar.stdout + scalar.stderr
        assert f'hash={summaries[0]}' in scalar.stdout


@pytest.mark.parametrize('mode', (1, 2))
def test_wrapped_palette_epochs(native_runtime, tmp_path, mode):
    runtime = tmp_path / 'runtime'
    runtime.mkdir(mode=0o700)
    env = {k: v for k, v in os.environ.items() if not k.startswith(('PS2_', 'AT1_'))}
    env.update(PS2_GPU_BACKEND='vulkan', PS2_GPU_FALLBACK='1', PS2_SCALE='1', PS2_TILE_THREAD='0',
               PS2_GPU_SUBMIT_THREAD=str(mode), XDG_RUNTIME_DIR=str(runtime), XDG_CACHE_HOME=str(tmp_path / 'cache'))
    case = 'wrapped-palette-epochs'
    for depth in (2, 3, 4):
        selected = env if depth == 2 else env | {'AT1_GPU_SUBMISSION_DEPTH_QA': str(depth)}
        result = subprocess.run([native_runtime, case], env=selected, capture_output=True, text=True, timeout=120)
        log = result.stdout + result.stderr
        assert result.returncode == 0 and f'PASS {case}' in log and 'Validation Error' not in log, log
        assert f'wrapped palette depth={depth} mode={mode} epochs=5 loads=' in log, log


@pytest.mark.parametrize('mode', (0, 1, 2))
@pytest.mark.parametrize('upload', (False, True))
def test_dense_scene_preserves_color_depth_and_palette(native_runtime, tmp_path, mode, upload):
    runtime = tmp_path / 'runtime'
    runtime.mkdir(mode=0o700)
    env = {k: v for k, v in os.environ.items() if not k.startswith(('PS2_', 'AT1_'))}
    env.update(PS2_GPU_BACKEND='vulkan', PS2_GPU_FALLBACK='1', PS2_SCALE='1', PS2_TILE_THREAD='0',
               PS2_GPU_SUBMIT_THREAD=str(mode), XDG_RUNTIME_DIR=str(runtime),
               XDG_CACHE_HOME=str(tmp_path / 'cache'))
    case = 'paired-scene-epochs' + ('-upload' if upload else '')
    result = subprocess.run([native_runtime, case], env=env, capture_output=True, text=True, timeout=120)
    log = result.stdout + result.stderr
    assert result.returncode == 0 and f'PASS {case}' in log and 'Validation Error' not in log, log


@pytest.mark.parametrize('scale', (1, 2))
def test_latched_palette_reads_native_attachments(native_runtime, tmp_path, scale):
    runtime = tmp_path / 'runtime'
    runtime.mkdir(mode=0o700)
    env = {k: v for k, v in os.environ.items() if not k.startswith(('PS2_', 'AT1_'))}
    env.update(PS2_GPU_BACKEND='vulkan', PS2_GPU_FALLBACK='1', PS2_SCALE=str(scale),
               PS2_TILE_THREAD='0', PS2_GPU_SUBMIT_THREAD='0', XDG_RUNTIME_DIR=str(runtime),
               XDG_CACHE_HOME=str(tmp_path / 'cache'))
    for eager in (0, 1):
        for case in ('native-palette-latch', 'disjoint-import-native'):
            result = subprocess.run([native_runtime, case],
                                    env=env | {'AT1_PACKED_EXPORT_EAGER_QA': str(eager)},
                                    capture_output=True, text=True, timeout=120)
            log = result.stdout + result.stderr
            assert result.returncode == 0 and f'PASS {case}' in log and 'Validation Error' not in log, log


@pytest.mark.parametrize('scale', (1, 2))
def test_local_copy_preserves_color_depth_and_packed_source_pixels(native_runtime, tmp_path, scale):
    runtime = tmp_path / 'runtime'
    runtime.mkdir(mode=0o700)
    env = {k: v for k, v in os.environ.items() if not k.startswith(('PS2_', 'AT1_'))}
    env.update(PS2_GPU_BACKEND='vulkan', PS2_GPU_FALLBACK='1', PS2_SCALE=str(scale),
               PS2_TILE_THREAD='0', PS2_GPU_SUBMIT_THREAD='0', XDG_RUNTIME_DIR=str(runtime),
               XDG_CACHE_HOME=str(tmp_path / 'cache'))
    for eager in (0, 1):
        result = subprocess.run([native_runtime, 'copy-export-scope'],
                                env=env | {'AT1_PACKED_EXPORT_EAGER_QA': str(eager)},
                                capture_output=True, text=True, timeout=120)
        log = result.stdout + result.stderr
        assert result.returncode == 0 and 'Validation Error' not in log, log
        assert 'PASS copy-export-scope' in log, log
        for case in ('copy-native-source', 'copy-native-low-lanes', 'copy-native-halfwords', 'copy-resident', 'copy-resident-halfwords', 'copy-resident-rgb24',
                     'copy-resident-color-formats', 'copy-resident-z32', 'copy-resident-z-to-color', 'copy-resident-color-to-z',
                     'copy-resident-z32-from-z24', 'copy-resident-z32-from-z16', 'copy-resident-z32-from-z16s', 'copy-resident-z24',
                     'copy-resident-z16', 'copy-resident-z16s'):
            result = subprocess.run([native_runtime, case],
                                    env=env | {'AT1_PACKED_EXPORT_EAGER_QA': str(eager)},
                                    capture_output=True, text=True, timeout=120)
            log = result.stdout + result.stderr
            assert result.returncode == 0 and 'Validation Error' not in log, log


@pytest.mark.parametrize('scale', (1, 2))
@pytest.mark.parametrize('case', ('sync', 'async', 'authored-sync', 'authored-async',
                                 'upload-copy', 'native-copy-upload', 'restore', 'invalid-hd-table', 'bridge-plane-order',
                                 'bridge-custom-chart', 'bridge-independent-planes',
                                 'wide-after-offscreen', 'classic-after-offscreen',
                                 'wide-textured-after-offscreen', 'classic-textured-after-offscreen',
                                 'fitted-16x10-after-offscreen', 'wide-qhd-after-offscreen', 'custom-after-offscreen',
                                 'packed-texture-import', 'mip-chain', 'complete-import', 'scoped-texture-reuse', 'latched-palette-reuse', 'partial-alias-import', 'bounded-dma-import', 'sparse-import', 'authored-mixed-depth', 'binding-reuse',
                                 'render-pass-materials', 'circular-materials', 'render-pass-alias', 'exact-blend',
                                 'exact-blend-clipped', 'exact-blend-depth', 'pabe-materials',
                                 'native-image-formats', 'native-image-palettes',
                                 'native-image-lifetime', 'native-image-materialization', 'native-image-identity',
                                 'native-surface-material','native-unclipped-images'))
def test_public_source_memory(native_runtime, tmp_path, scale, case):
    runtime = tmp_path / 'runtime'
    runtime.mkdir(mode=0o700)
    env = {k: v for k, v in os.environ.items() if not k.startswith(('PS2_', 'AT1_'))}
    env.update(PS2_GPU_BACKEND='vulkan', PS2_GPU_FALLBACK='1', PS2_SCALE=str(scale),
               PS2_GPU_SUBMIT_THREAD='0', PS2_TILE_THREAD='0', XDG_RUNTIME_DIR=str(runtime),
               XDG_CACHE_HOME=str(tmp_path / 'cache'), AT1_RENDER_TAIL_TRACE='1:3' if case == 'exact-blend-clipped' else '1:2')
    if case == 'authored-mixed-depth':
        # This case asserts a snapshot. Capable adapters otherwise use direct sync.
        env['AT1_AUTHORED_DEPTH_SNAPSHOT_QA'] = '1'
    result = subprocess.run([native_runtime, case], env=env, capture_output=True, text=True, timeout=120)
    log = result.stdout + result.stderr
    assert result.returncode == 0, log
    assert 'on Vulkan' in log and f'PASS {case}' in log and 'Validation Error' not in log, log


def test_retail_quad_source_material_pixels(native_runtime, wide_stage, tmp_path):
    from ui.test_native_ui_texture_source import run_retail_source_fixture
    packet = tmp_path / 'retail-quads.bin'
    run_retail_source_fixture(wide_stage, tmp_path, packet)
    runtime = tmp_path / 'runtime'
    runtime.mkdir(mode=0o700)
    env = {k: v for k, v in os.environ.items() if not k.startswith(('PS2_', 'AT1_'))}
    env.update(PS2_GPU_BACKEND='vulkan', PS2_GPU_FALLBACK='1', PS2_GPU_SUBMIT_THREAD='0',
               PS2_TILE_THREAD='0', XDG_RUNTIME_DIR=str(runtime), XDG_CACHE_HOME=str(tmp_path / 'cache'))
    for scale in (1, 2):
        result = subprocess.run([native_runtime, 'native-source-quad', packet],
                                env=env | {'PS2_SCALE': str(scale)}, capture_output=True, text=True, timeout=120)
        log = result.stdout + result.stderr
        assert result.returncode == 0, log
        assert 'on Vulkan' in log and 'PASS native-source-quad' in log and 'Validation Error' not in log, log
        print(log)
