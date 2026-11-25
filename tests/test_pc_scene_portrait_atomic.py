"""Run the complete portrait recording/prepare/encode path on offscreen Vulkan."""
import os
from pathlib import Path
import subprocess

import pytest
from test_pc_scene_sprite_owner import scope

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'upstream/runtime/runtime'
GPU = RUNTIME / 'src/gs/gpu'
SDK = Path(os.environ.get('WGPU_NATIVE_DIR', ROOT.parents[1] /
                          'toolchains/ps2-native-deps/linux-x64/wgpu-native-v29.0.1.1'))


def run_scene_fixture(tmp_path, source, *args):
    library = SDK / 'lib/libwgpu_native.so'
    if not library.is_file():
        pytest.skip('supply the existing pinned Linux WGPU_NATIVE_DIR')
    hw, gs_shader = ((GPU / name).read_text() for name in ('hwdraw.wgsl', 'gs.wgsl'))
    gs = (GPU.parent / 'gs.cpp').read_text()
    gpu = (GPU / 'gpu.cpp').read_text()
    setup = '\n'.join(scope(gpu, name) for name in ('std::uint32_t z_max(',
                      'void fmt_words(std::uint32_t psm, std::uint32_t bp, std::uint32_t bw, std::uint32_t *out) {',
                      'std::uint32_t make_setup('))
    tables = gs[gs.index('std::uint32_t g_off32['):gs.index('void raise(std::uint32_t bit)')]
    (tmp_path / 'source_over_inputs.inc').write_text(
        f'extern const char kHwShader[] = R"GS({hw})GS";\n'
        f'const char kFixtureGsShader[] = R"GS({gs_shader})GS";\n'
        'namespace ps2::gs {\nstd::uint8_t g_memory[kMemorySize]{};\n'
        + tables + scope(gs, 'void swizzle_tables(') + '\n}\n'
        'namespace { using namespace ps2::gs; unsigned g_clut_slot = 0;\n' + setup + '\n}\n')
    binary = tmp_path / Path(source).stem
    subprocess.run([os.environ.get('CXX', 'g++'), '-std=c++20', '-DPS2_GPU', '-O1', '-ffp-contract=off',
                    '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections', '-pthread',
                    *['-I' + str(p) for p in (tmp_path, GPU, RUNTIME / 'src', RUNTIME / 'include',
                                              RUNTIME.parent / 'engine/include', ROOT / 'native', SDK / 'include')],
                    str(ROOT / 'tests' / source), str(library),
                    '-Wl,-rpath,' + str(library.parent), '-o', str(binary)], check=True, timeout=180)
    env = {k: v for k, v in os.environ.items() if not k.startswith('PS2_')}
    env['XDG_RUNTIME_DIR'] = str(tmp_path)
    subprocess.run([str(binary), *map(str, args)], check=True, timeout=90, env=env)


def test_atomic_portrait_recording(tmp_path):
    run_scene_fixture(tmp_path, 'pc_scene_portrait_atomic_wgpu.cpp')
