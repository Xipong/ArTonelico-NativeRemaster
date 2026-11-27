"""Execute the production HUD draw adapter with real GS/material consumers.

Only queue retirement and window Canvas submission are controlled boundaries.
No original game producer, raster, WGPU presentation or visual acceptance is
claimed. The separate source/transport and shader/readback fixtures cover those
boundaries. AT1_HUD_SOURCE_ROOT allows an integration worktree to supply the
production files while this test itself remains in an isolated checkout.
"""
from pathlib import Path
import hashlib
import os
import re
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def scope(source, marker):
    start = source.index(marker)
    opening = source.index('{', start)
    masked = re.sub(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'',
                    lambda m: ' ' * len(m.group()), source[opening:], flags=re.S)
    depth = 0
    for index, char in enumerate(masked):
        depth += (char == '{') - (char == '}')
        if depth == 0:
            return source[start:opening + index + 1]
    raise ValueError('Unbalanced C++ scope: ' + marker)


def prepare_dependencies(source_root, tmp_path):
    """Keep adapter/material scopes identical for CPU and connected GPU gates."""
    runtime = source_root / 'upstream/runtime/runtime'
    gpu = runtime / 'src/gs/gpu'
    gs_source = (runtime / 'src/gs/gs.cpp').read_text()
    gpu_source = (gpu / 'gpu.cpp').read_text()
    hd_source = (gpu / 'at1_hd_gpu.inc').read_text()
    tables = gs_source[gs_source.index('std::uint32_t g_off32['):
                       gs_source.index('std::uint32_t wrap(')]
    tables += '\n' + scope(gs_source, 'void swizzle_tables(')
    (tmp_path / 'hud_gs_tables.inc').write_text(tables)
    helpers = [scope(gpu_source, 'void fmt_words(std::uint32_t psm, std::uint32_t bp, std::uint32_t bw, std::uint32_t *out) {'),
               scope(hd_source, 'at1::hd::Location hd_locate(')]
    (tmp_path / 'hud_address_helpers.inc').write_text('\n'.join(helpers))
    bindings = [scope(hd_source, 'void hd_bind_sources() {'),
                scope(hd_source, 'at1::hd::Request hd_request(')]
    (tmp_path / 'hud_material_bindings.inc').write_text('\n'.join(bindings))
    # Keep the literal production entry gate, including ordering relative to
    # native_ui_bridge. The unrelated game-buffer raster tail is out of scope.
    admission = scope(gpu_source, 'bool draw_native_ui(const State &state,')
    admission = admission[:admission.index('    std::vector<std::uint32_t> glyph_words;')]
    assert 'draw_hud_caption(state,canvas,reason)' in admission
    admission = admission.replace('bool draw_native_ui(', 'bool fixture_native_ui(', 1)
    (tmp_path / 'hud_caption_admission.inc').write_text(
        admission + '    ++boundary::source_captions;\n    return true;\n}\n')
    return runtime, gpu


def test_production_hud_admission_and_materials(tmp_path):
    source_root = Path(os.environ.get('AT1_HUD_SOURCE_ROOT', ROOT))
    runtime, gpu = prepare_dependencies(source_root, tmp_path)
    binary = tmp_path / 'native-hud-gpu'
    flags = ['-std=c++20', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
             '-Wno-unused-function', '-pthread', '-ffp-contract=off',
             '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie']
    includes = [tmp_path, gpu, source_root / 'native', runtime / 'include', runtime / 'src']
    command = [*shlex.split(os.environ.get('CXX', 'g++')), *flags,
               *('-I' + str(path) for path in includes),
               str(ROOT / 'tests/native_hud_gpu_cpu.cpp'), str(gpu / 'at1_hd_textures.cpp'),
               '-o', str(binary)]
    compiled = subprocess.run(command, text=True, capture_output=True, timeout=180)
    assert compiled.returncode == 0, compiled.stdout + compiled.stderr
    env = {key: value for key, value in os.environ.items() if not key.startswith('PS2_')}
    env['ASAN_OPTIONS'] = 'detect_leaks=0:halt_on_error=1'
    result = subprocess.run([str(binary)], env=env, text=True, capture_output=True, timeout=90)
    assert result.returncode == 0, result.stdout + result.stderr
    assert 'NATIVE_HUD_GPU PASS' in result.stdout
    print(result.stdout.strip())
    print('production_hud_sha256=' + hashlib.sha256((gpu / 'at1_hud_gpu.inc').read_bytes()).hexdigest())
