"""Execute the production HUD draw adapter with real GS/material consumers.

Only queue retirement and encoded window submission are controlled boundaries.
No original game producer, raster, Vulkan presentation or visual acceptance is
claimed. The separate source/transport and shader/readback fixtures cover those
boundaries. AT1_HUD_SOURCE_ROOT allows an integration worktree to supply the
production files while this test itself remains in an isolated checkout.
"""
from pathlib import Path
import os
import shlex
import subprocess
import sys

from native_fixture_build import core_includes

ROOT = Path(__file__).resolve().parents[1]


def build_cpu_hud(source_root, binary, headers=None):
    runtime = source_root / 'upstream/runtime/runtime'
    gpu = runtime / 'src/render/gpu'
    includes = [source_root / 'native', gpu, runtime / 'src', runtime / 'include',
                runtime.parent / 'engine/include', *core_includes(source_root)]
    if headers:
        includes.insert(0, headers)
    renderer = runtime / 'src/render'
    # Follow the HUD/material producer chain. Queue consumption, scene capture
    # and presentation are covered by the connected Vulkan fixture below it.
    renderer_sources = [renderer / 'renderer.cpp', renderer / 'source/material.cpp']
    display_sources = [gpu / 'display' / name for name in
                       ('device.cpp', 'hud.cpp', 'images.cpp', 'source.cpp', 'state.cpp', 'surface.cpp')]
    compiler = shlex.split(os.environ.get('CXX', 'g++'))
    macros = subprocess.check_output([*compiler, '-dM', '-E', '-x', 'c++', '-'], input=b'')
    # GCC's ASan globals table otherwise retains unused Vulkan entry points.
    sanitizer_flags = ['--param=asan-globals=0'] if b'__GNUC__' in macros and b'__clang__' not in macros else []
    command = [*compiler, '-std=c++20', *sanitizer_flags,
               '-O0', '-ffp-contract=off', '-ffunction-sections', '-fdata-sections',
               '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
               '-pthread', '-Wl,--gc-sections,-z,start-stop-gc',
               *('-I' + str(path) for path in includes),
               str(ROOT / 'tests/native_hud_gpu_cpu.cpp'), *(str(path) for path in renderer_sources),
               *(str(path) for path in display_sources),
               '-Wl,--wrap=_ZN3ps28renderer3gpu6detail9flush_allEv',
               '-Wl,--wrap=_ZN3ps28renderer3gpu6detail19stage_window_packetEN3at19window_ui6PacketE',
               str(gpu / 'at1_hd_textures.cpp'), '-o', str(binary)]
    subprocess.run(command, check=True, timeout=240)


def test_production_hud_admission_and_materials(tmp_path):
    source_root = Path(os.environ.get('AT1_HUD_SOURCE_ROOT', ROOT))
    binary = tmp_path / 'native-hud-gpu'
    build_cpu_hud(source_root, binary)
    env = {key: value for key, value in os.environ.items() if not key.startswith('PS2_')}
    env['ASAN_OPTIONS'] = 'detect_leaks=0:halt_on_error=1'
    result = subprocess.run([str(binary)], env=env, text=True, capture_output=True, timeout=90)
    assert result.returncode == 0, result.stdout + result.stderr
    assert 'NATIVE_HUD_GPU PASS' in result.stdout
    print(result.stdout.strip())
    if game_data := os.environ.get('AT1_INSTALLED_TEST_DATA'):
        loose = tmp_path / 'loose-battle'
        exported = subprocess.run([sys.executable, str(source_root/'tools/export_loose_resources.py'),
            '--game-data', game_data, '--output', str(loose)],
            text=True, capture_output=True, timeout=60)
        assert exported.returncode == 0, exported.stdout + exported.stderr
        retail = subprocess.run([str(binary),'retail-battle-formats',str(loose)], env=env,
                                text=True, capture_output=True, timeout=90)
        assert retail.returncode == 0, retail.stdout + retail.stderr
        assert 'NATIVE_HUD_RETAIL_BATTLE PASS' in retail.stdout
        print(retail.stdout.strip())
