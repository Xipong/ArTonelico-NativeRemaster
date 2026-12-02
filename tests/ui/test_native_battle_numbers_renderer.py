"""Typed numeric consumer and native material inheritance, without a game window."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import hashlib
import json
import os
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[2]
RT = ROOT / 'upstream/runtime/runtime'
GPU = RT / 'src/render/gpu'


def run_fixture(tmp_path, name, extra=()):
    binary = tmp_path / name
    command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1', '-g',
               '-Wall', '-Wextra', '-Werror', '-Wno-unused-function', '-pthread',
               '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
               *('-I' + str(p) for p in (tmp_path, ROOT / 'native', GPU, RT / 'include', RT / 'src',
                                         RT.parent / 'engine/include')),
               str(ROOT / 'tests' / (name + '.cpp')), *map(str, extra), '-o', str(binary)]
    built = subprocess.run(command, text=True, capture_output=True, timeout=180)
    assert built.returncode == 0, built.stdout + built.stderr
    run = subprocess.run([str(binary)], text=True, capture_output=True, timeout=90,
                         env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
    assert run.returncode == 0, run.stdout + run.stderr
    result = json.loads(run.stdout)
    result['source_slice_sha256'] = hashlib.sha256(b''.join(p.read_bytes() for p in sorted(tmp_path.glob('*.inc')))).hexdigest()
    Path(os.environ['AGENT_OUT_DIR'], name + '.json').write_text(json.dumps(result) + '\n')
    return result


def test_typed_battle_number_consumer(tmp_path):
    from cpp_fixture_support import scope
    source = (GPU / 'gpu.cpp').read_text()
    hd = (GPU / 'at1_hd_gpu.inc').read_text()
    ingress = (GPU / 'native_image_ingress.inc').read_text()
    helper = scope(ingress, 'owned_image::PalettePatch palette_patch(')
    helper += scope(ingress, 'std::shared_ptr<const owned_image::Palette> native_palette_view(')
    helper += scope(source, 'struct BattleNumberAtlas {') + ';'
    helper += scope(source, 'std::optional<BattleNumberAtlas> battle_number_atlas(')
    helper += scope(hd, 'bool compose_battle_numbers(')
    (tmp_path / 'number_helpers.inc').write_text(helper)
    (tmp_path / 'number_consumer.inc').write_text(scope(source, 'bool draw_battle_numbers('))
    renderer = (RT / 'src/render/renderer.cpp').read_text()
    scope_names = [
        'authored_scene::transport::Stamp native_ui_stamp(',
        'bool publish_native_ui(', 'bool render_battle_numbers(', 'bool submit_battle_numbers(',
        'bool render_native_ui(', 'bool submit_native_ui(', 'WindowUiResult render_window_ui(',
        'bool submit_window_ui(', 'void consume_native_ui(',
    ]
    first = renderer.index('using NativeUiWork=')
    last = renderer.index(scope_names[0], first)
    helpers = renderer[first:last] + scope(renderer, 'enum class WindowUiResult') + ';\n'
    helpers += '\n'.join(scope(renderer, signature) for signature in scope_names)
    helpers = '#define PS2_GPU\n' + helpers + '\n#undef PS2_GPU\n'
    (tmp_path / 'ordered_native_ui.inc').write_text(helpers)
    result = run_fixture(tmp_path, 'native_battle_numbers_renderer_cpu', [RT / 'src/render/queue.cpp'])
    assert result['checks'] >= 100
    assert not result['game_launched']


def test_numeric_source_material_inheritance(tmp_path):
    from cpp_source import scope
    source = (RT / 'src/render/renderer.cpp').read_text()
    bodies = scope(source, 'struct WorldMaterialBinding {') + ';\n'
    bodies += 'std::array<WorldMaterialBinding,2> g_world_material_bindings{};\n'
    bodies += scope(source, 'void apply_world_material(const scene_source::WorldMaterial &material)') + '\n'
    bodies += scope(source, 'void retire_battle_numbers(const at1::battle_numbers::Draw &draw) {')
    (tmp_path / 'number_material.inc').write_text(bodies)
    result = run_fixture(tmp_path, 'native_battle_numbers_material_cpu')
    assert result['cases'] == 1024 and result['checks'] >= 7000
    assert result['opaque_cases'] == 512 and result['faded_cases'] == 512
