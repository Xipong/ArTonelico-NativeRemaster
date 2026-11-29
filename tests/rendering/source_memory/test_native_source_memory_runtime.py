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
    lib = (sdk / 'lib/libwgpu_native.so').resolve(strict=True)
    obj = tmp_path_factory.mktemp('source-memory-runtime')
    bound = obj / 'bound'
    test_dir = Path('tests')
    inputs = [test_dir / 'native_source_memory_runtime_wgpu.cpp', test_dir / 'native_wgpu_boundaries.cpp']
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
    bounds.write_text('#define AT1_NATIVE_WGPU_WITH_GS\n' + snapshot[test_dir / 'native_wgpu_boundaries.cpp'].decode()
                      + '\nnamespace ps2 { unsigned video_options(){return 0;} namespace hitch { double thread_cpu_ms(){return 0;} } }\n')
    # The table builder is internal to gs.cpp. Run it, but don't start the
    # unrelated EE/GS scheduler or initialize the renderer twice through gs::init.
    memory = obj / 'memory.cpp'
    memory.write_text('#include "gs/gs.cpp"\nnamespace ps2::gs { void fixture_build_tables() { build_tables(); } }\n')
    engine = bound / RUNTIME / 'engine'
    runtime = bound / RUNTIME / 'runtime'
    sources = [bound / inputs[0], bounds, shaders, memory,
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
    subprocess.run([cxx, *objects, '-Wl,--gc-sections', '-Wl,--wrap=wgpuCommandEncoderBeginComputePass',
                    '-Wl,--wrap=wgpuComputePassEncoderDispatchWorkgroups', '-Wl,--wrap=wgpuCommandEncoderCopyTextureToTexture',
                    '-Wl,--wrap=wgpuDeviceCreateTexture', '-Wl,--wrap=wgpuTextureRelease',
                    '-Wl,--wrap=wgpuTextureViewRelease', '-pthread', lib, '-Wl,-rpath,' + str(lib.parent), '-o', binary],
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
    scene_calls = []
    world_passes = []
    for joined in (0, 1):
        run_env = env if joined else env | {'AT1_PACKED_CLUT_SCENE_QA': '0'}
        result = subprocess.run([native_runtime, case], env=run_env,
                                capture_output=True, text=True, timeout=120)
        log = result.stdout + result.stderr
        assert result.returncode == 0 and f'PASS {case}' in log and 'Validation Error' not in log, log
        want = 3 if boundary == 'middle' else 2 if boundary in ('clean', 'world', 'nibble') else 12
        summary = re.search(rf'packed CLUT boundary={boundary} dispatches={want} slots=13 hash=([0-9a-f]{{16}})', log)
        assert summary, log
        if want == 2:
            assert '[packed-clut-batch] frame=1 first=2 end=13 loads=11' in log, log
        trace = re.findall(r'^\[at1-gpu-frontier\].*?scene_calls=(\d+)', log, re.M)
        assert len(trace) == 1, log
        scene_calls.append(int(trace[0]))
        world_passes.append(sum(map(int,re.findall(r'kind=scene-world-render-passes frame=1 a=(\d+)', log))))
        print(summary[0], 'scene_calls=', scene_calls[-1], 'world_passes=', world_passes[-1])
        summaries.append(summary[1])
    assert summaries[0] == summaries[1]
    if boundary in ('middle', 'nibble'):
        scalar = subprocess.run([native_runtime, case], env=env | {'AT1_PACKED_CLUT_FRONT_QA': '0'},
                                capture_output=True, text=True, timeout=120)
        assert scalar.returncode == 0, scalar.stdout + scalar.stderr
        assert f'dispatches=12 slots=13 hash={summaries[0]}' in scalar.stdout
    if boundary == 'middle':
        assert scene_calls[1] < scene_calls[0]
    elif boundary in ('clean', 'world', 'nibble'):
        assert scene_calls[1] == scene_calls[0]-9
        if boundary == 'world':
            assert 0 < world_passes[1] < world_passes[0]
    else:
        assert scene_calls[1] == scene_calls[0]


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
        assert f'wrapped palette depth={depth} mode={mode} epochs=5 loads=2560 checked_entries=512' in log, log


@pytest.mark.parametrize('mode', (1, 2))
def test_paired_scene_epochs(native_runtime, tmp_path, mode):
    runtime = tmp_path / 'runtime'
    runtime.mkdir(mode=0o700)
    env = {k: v for k, v in os.environ.items() if not k.startswith(('PS2_', 'AT1_'))}
    env.update(PS2_GPU_BACKEND='vulkan', PS2_GPU_FALLBACK='1', PS2_SCALE='1', PS2_TILE_THREAD='0',
               XDG_RUNTIME_DIR=str(runtime), XDG_CACHE_HOME=str(tmp_path / 'cache'), AT1_GPU_FRONTIER_TRACE='1:1')

    def run(pair, selected_mode=mode, upload=False):
        case = 'paired-scene-epochs' + ('-upload' if upload else '')
        result = subprocess.run([native_runtime, case], env=env | {
            'AT1_SCENE_ENCODER_COALESCE_QA': str(pair), 'PS2_GPU_SUBMIT_THREAD': str(selected_mode),
        }, capture_output=True, text=True, timeout=120)
        log = result.stdout + result.stderr
        assert result.returncode == 0 and f'PASS {case}' in log and 'Validation Error' not in log, log
        (row,) = (line for line in log.splitlines() if line.startswith('[at1-gpu-frontier]'))
        counts = {k: int(v) for k, v in re.findall(r'\b(frame|serial|prefixes|coalesced_cuts)=(\d+)', row)}
        worker = [line for line in log.splitlines() if line.startswith('[at1-gpu-frontier-post]')]
        if selected_mode:
            (post,) = worker
            final = {k: int(v) for k, v in re.findall(r'(\w+)=(\d+)', post)}
            assert (final['frame'], final['serial']) == (counts['frame'], counts['serial']), log
            assert final['finish_ns'] > 0 and final['end']-final['begin'] == final['finish_ns']+final['queue_ns'], log
        else:
            assert not worker, log
        submits = re.search(r'scene epoch submits=(\d+)', log)
        assert submits and int(submits[1]) == counts['prefixes'] + 1, log
        return counts['prefixes'], counts['coalesced_cuts']

    reference, kept = run(0)
    assert reference >= 3 and kept == 0
    physical, kept = run(1)
    assert (physical, kept) == (reference // 2, (reference + 1) // 2)
    assert run(1, selected_mode=0) == (reference, 0)
    unrelated = run(1, upload=True)
    assert unrelated == run(0, upload=True) and unrelated[1] == 0
    print(f'worker mode={mode}: physical finish {reference+1} -> {physical+1}; {kept} logical cuts stayed ordered')


@pytest.mark.parametrize('mode', (1, 2))
def test_posted_mixed_scene_epochs(native_runtime, tmp_path, mode):
    runtime = tmp_path / 'runtime'
    runtime.mkdir(mode=0o700)
    env = {k: v for k, v in os.environ.items() if not k.startswith(('PS2_', 'AT1_'))}
    env.update(PS2_GPU_BACKEND='vulkan', PS2_GPU_FALLBACK='1', PS2_SCALE='1',
               PS2_TILE_THREAD='0', PS2_GPU_SUBMIT_THREAD=str(mode), AT1_GPU_FRONTIER_TRACE='1:1',
               XDG_RUNTIME_DIR=str(runtime), XDG_CACHE_HOME=str(tmp_path / 'cache'))
    counts = []
    for overlap, prefinish in ((0, 0), (1, 0), (1, 1)):
        case = 'paired-scene-epochs-upload'
        run_env = env | {'AT1_SCENE_SUFFIX_PREFINISH_QA': str(prefinish)}
        if not overlap:
            run_env['AT1_SCENE_PREFIX_POST_QA'] = '0'
        result = subprocess.run([native_runtime, case], env=run_env, capture_output=True, text=True, timeout=120)
        log = result.stdout + result.stderr
        # The executable checks actual texture upload bytes, palette color,
        # exact depth, and indexed submission count on both paths.
        assert result.returncode == 0 and f'PASS {case}' in log and 'Validation Error' not in log, log
        (row,) = (line for line in log.splitlines() if line.startswith('[at1-gpu-frontier]'))
        fields = {k: int(v) for k, v in re.findall(r'(\w+)=(\d+)', row)}
        assert fields['bounded_stream'] == 0 and fields['prefixes'] >= 3, log
        assert fields['posted_prefixes'] == overlap * fields['prefixes'], log
        counts.append(fields['prefixes'])
    assert len(set(counts)) == 1
    print(f'mixed ordered prefixes: worker mode={mode}, posted={counts[1]}, same exact color/depth/upload')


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
def test_local_copy_exports_only_for_intersecting_packed_pages(native_runtime, tmp_path, scale):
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
        assert f'copy export deferred={0 if eager else 4}' in log, log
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
                                 'upload-copy', 'native-copy-upload', 'restore', 'bridge-plane-order',
                                 'bridge-custom-chart', 'bridge-independent-planes',
                                 'wide-after-offscreen', 'classic-after-offscreen',
                                 'wide-textured-after-offscreen', 'classic-textured-after-offscreen',
                                 'fitted-16x10-after-offscreen', 'wide-qhd-after-offscreen', 'custom-after-offscreen',
                                 'packed-texture-import', 'mip-chain', 'complete-import', 'scoped-texture-reuse', 'latched-palette-reuse', 'partial-alias-import', 'bounded-dma-import', 'sparse-import', 'authored-mixed-depth', 'binding-reuse',
                                 'render-pass-materials', 'circular-materials', 'render-pass-alias', 'exact-blend',
                                 'exact-blend-clipped', 'exact-blend-depth'))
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
    def events(kind, frame):
        return [(int(a), int(b)) for a, b in re.findall(
            rf'kind={kind} frame={frame} a=(\d+) b=(\d+)', log)]

    if case == 'binding-reuse':
        assert events('scene-render-passes', 1) == [(1, 32)], log
        assert events('scene-bind-groups', 1) == [(1, 31)], log
    if case == 'latched-palette-reuse':
        imports = events('scene-texture-import', 1)
        assert (sum(m for m, _ in imports), sum(h for _, h in imports)) == (4, 1), log
        residency = events('scene-texture-residency', 1)
        assert residency and all(size > 0 and evictions == 0 for size, evictions in residency), log
        assert sum(revisions for revisions, _ in events('scene-texture-revised', 1)) >= 1, log
    if case == 'render-pass-materials':
        assert events('scene-render-passes', 1) == [(1, 8)], log
        # The two alternating real texture handles need only two descriptors.
        assert events('scene-bind-groups', 1) == [(2, 6)], log
    if case == 'circular-materials':
        assert events('scene-render-passes', 1) == [(1, 32)], log
        assert events('scene-bind-groups', 1) == [(12, 20)], log
    if case == 'render-pass-alias':
        assert sum(passes for passes, _ in events('scene-render-passes', 1)) == 2, log
    if case == 'exact-blend':
        assert events('scene-render-passes', 1) == [(1, 2)], log
        assert not events('scene-destination-copy', 1), log
        copies = events('scene-destination-copy', 2)
        assert len(copies) == 1 and copies[0][0] == 2 and 0 < copies[0][1] <= 192, log
    if case == 'exact-blend-clipped':
        assert not events('scene-destination-copy', 2), log
        assert not events('scene-render-passes', 2), log
        assert events('scene-render-passes', 3) == [(1, 1)], log
        (copy,) = events('scene-destination-copy', 3)
        assert copy[0] == 1 and 0 < copy[1] < 4096, log
    if case == 'exact-blend-depth':
        copies = events('scene-destination-copy', 2)
        assert len(copies) == 2 and all(n == 1 and 0 < size <= 96 for n, size in copies), log
        assert events('scene-exact-z-copy', 2) == copies, log
