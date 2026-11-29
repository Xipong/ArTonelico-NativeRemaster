"""The shipped WGPU graph must never compile or dispatch the retired GS raster."""
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[3]
RUNTIME = ROOT / 'upstream/runtime'
SHADERS = RUNTIME / 'runtime/src/gs/gpu'


def test_player_build_contains_one_geometry_renderer_and_source_memory_kernels():
    cmake = (RUNTIME / 'CMakeLists.txt').read_text()
    assert not (SHADERS / 'gs.wgsl').exists()
    assert re.search(r'-DSRC=\S*/hwdraw\.wgsl\s+\S+\s+-DNAME=kHwShader\b', cmake)
    assert re.search(r'-DSRC=\S*/source_memory\.wgsl\s+\S+\s+-DNAME=kSourceMemoryShader\b', cmake)
    assert 'The native player requires wgpu-native; software rendering is retired' in cmake
    assert not re.search(r'(?<![\w/])(?:runtime/src/gs/gpu/)?(?:gs\.wgsl|tiles\.cpp)\b',
                         '\n'.join(line for line in cmake.splitlines() if not line.lstrip().startswith('#')))
    memory = (SHADERS / 'source_memory.wgsl').read_text()
    compute = re.findall(r'@compute\s+@workgroup_size\([^)]*\)\s*fn\s+(\w+)', memory)
    assert len(compute) == memory.count('@compute')
    assert set(compute) == {
        'upload', 'copy_read', 'copy_write', 'load_clut', 'display', 'resolve',
        'pc_scene_canvas', 'pc_scene_canvas_capture', 'pc_scene_canvas_replay',
    }
    assert '@fragment' not in memory and '@vertex' not in memory
    native = (SHADERS / 'hwdraw.wgsl').read_text()
    assert '@vertex' in native and '@fragment' in native


def test_gpu_command_has_no_packed_raster_dispatch():
    command = (SHADERS / 'gpu.cpp').read_text()
    assert re.search(r'enum Pipeline\s*\{[^}]*\bkSceneDraw\b[^}]*\}', command)
    assert not re.search(r'\bkRaster\b|\bkGsShader\b', command)
    assert 'hw::scene_batch(' in command
    assert 'if (native_command(c.pipeline)) continue;' in command
