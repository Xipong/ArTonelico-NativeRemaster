"""Production residency planner/upload/copy code, real WGPU ordered readback."""
import os
from pathlib import Path
import shlex
import subprocess

import pytest


ROOT = Path(__file__).resolve().parents[3]
GPU = ROOT / 'upstream/runtime/runtime/src/gs/gpu'


def test_same_submit_resident_aliases_and_fallback(tmp_path):
    sdk_root = os.environ.get('AT1_LINUX_WGPU_ROOT')
    if not sdk_root:
        pytest.skip('set AT1_LINUX_WGPU_ROOT for the pinned native Vulkan readback')
    sdk = Path(sdk_root)
    library = (sdk / 'lib/libat1_wgpu_hal.so').resolve(strict=True)
    source = (GPU / 'gpu.cpp').read_text()
    # Compile these production definitions verbatim; the surrounding GS
    # scheduler/window and fake API are deliberately absent from this fixture.
    sections = [source[source.index('struct Arena {'):source.index('// Private whole-image material:')],
                source[source.index('struct TitleIoCounters {'):source.index('struct TitleBackdrop {')],
                'At1HalBuffer g_data{};\n',
                source[source.index('template<class Write>\nvoid upload_arena('):
                       source.index('std::uint32_t g_clut_slot =')]]
    (tmp_path / 'resident_texture_production.hpp').write_text('\n'.join(sections))
    binary = tmp_path / 'resident-alias'
    subprocess.run([*shlex.split(os.environ.get('CXX', 'clang++')),
                    '-std=c++20', '-O2', '-UNDEBUG', '-Wall', '-Wextra', '-Werror', '-pthread',
                    '-I'+str(tmp_path), '-I'+str(GPU), '-I'+str(ROOT / 'native'), '-I'+str(sdk / 'include'),
                    str(ROOT / 'tests/rendering/textures/resident_texture_alias_wgpu.cpp'), str(library),
                    '-Wl,-rpath,'+str(library.parent), '-o', str(binary)], check=True, timeout=90)
    runtime = tmp_path / 'runtime'
    runtime.mkdir(mode=0o700)
    subprocess.run([str(binary)], check=True, timeout=60,
                   env={**os.environ, 'XDG_RUNTIME_DIR': str(runtime), 'XDG_CACHE_HOME': str(tmp_path / 'cache')})
