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


def test_indexed_cell_joins(tmp_path):
    run_scene_fixture(tmp_path, 'pc_scene_indexed_cells_wgpu.cpp')


def test_retail_jack_cell_joins(tmp_path, monkeypatch):
    import hashlib
    import struct

    elf_name, rpk_name = os.getenv('AT1_ELF'), os.getenv('AT1_RPK')
    if not elf_name or not rpk_name:
        pytest.skip('supply the private retail AT1_ELF and AT1_RPK')
    assert elf_name and rpk_name
    monkeypatch.syspath_prepend(str(ROOT / 'tools'))
    from extract_texture_localization import inventory  # pyright: ignore[reportMissingImports]
    from artonelico_resources import decompress_lzr  # pyright: ignore[reportMissingImports]

    row, = (r for r in inventory(elf_name, rpk_name)
            if r['root_name'] == 'res/BUC/BUC_04JACK2_01.tm2.lzr')
    with Path(rpk_name).open('rb') as stream:
        stream.seek(row['offset'])
        source = decompress_lzr(stream.read(row['size']))
    assert hashlib.sha256(source).hexdigest() == '77240db027278edebd34ccd8f2c119df51f67fb15fd2e1415d5fcc073a0e2f34'
    total, clut, raster, header, colors = struct.unpack_from('<IIIHH', source, 16)
    assert (total, clut, raster, header, colors) == (66608, 1024, 65536, 48, 256)
    indices = source[16 + header:16 + header + raster]
    cs = source[16 + header + raster:16 + total]
    # Effective linear CLUT latch: the stock TIM2 file stores CSM1 order.
    order = [(i & ~24) | ((i & 8) << 1) | ((i & 16) >> 1) for i in range(colors)]
    page = tmp_path / 'jack-t8-clut.bin'
    page.write_bytes(indices + b''.join(cs[4*i:4*i + 4] for i in order))
    run_scene_fixture(tmp_path, 'pc_scene_indexed_cells_wgpu.cpp', page)
