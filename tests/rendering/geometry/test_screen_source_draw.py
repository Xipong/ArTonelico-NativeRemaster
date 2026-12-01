"""Completed source shapes reach the renderer with their owned material and ink."""
import os
from pathlib import Path
import shlex
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tests'))
from cpp_source import scope


def test_source_screen_draw_order_and_ownership(tmp_path):
    runtime = ROOT / 'upstream/runtime/runtime'
    source = (runtime / 'src/render/renderer.cpp').read_text()
    body = scope(source, 'struct WorldMaterialBinding {') + ';\n'
    body += 'std::array<WorldMaterialBinding,2> g_world_material_bindings{};\n'
    body += '\n'.join(scope(source, signature) for signature in (
        'bool valid_screen(',
        'void apply_world_material(const scene_source::WorldMaterial &material)',
        'void draw_screen(const screen_source::Draw &draw, bool raster)',
        'bool submit_screen_material(',
    ))
    (tmp_path / 'screen_source_draw.inc').write_text(body)
    binary = tmp_path / 'screen-source-draw'
    subprocess.run([
        *shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1', '-g', '-DPS2_GPU',
        '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
        '-fno-sanitize-recover=all', '-no-pie',
        '-I' + str(ROOT / 'native'), '-I' + str(runtime / 'include'),
        '-I' + str(runtime / 'src'), '-I' + str(ROOT / 'upstream/runtime/engine/include'),
        '-I' + str(tmp_path), str(Path(__file__).with_name('screen_source_draw_cpu.cpp')),
        '-o', str(binary),
    ], check=True, timeout=90)
    subprocess.run([str(binary)], check=True, timeout=15,
                   env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
