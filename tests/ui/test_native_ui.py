"""Bounded native PC UI component gates; requires the workspace storage wrapper."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import hashlib
import json
import os
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[2]
RUNTIME = ROOT / 'upstream/runtime'


def test_native_ui_geometry_and_target_admission():
    output = Path(os.environ['AGENT_OBJ_DIR']) / 'native-ui-cpu'
    command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1', '-g',
               '-Wall', '-Wextra', '-Werror', '-I' + str(ROOT / 'native'),
               '-I' + str(RUNTIME / 'runtime/include'), '-I' + str(RUNTIME / 'runtime/src'),
               str(ROOT / 'tests/ui/native_ui_cpu.cpp'), '-o', str(output)]
    if os.environ.get('AT1_UI_SANITIZE') == '1':
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie']
    build = subprocess.run(command, text=True, capture_output=True, timeout=90)
    assert build.returncode == 0, build.stdout + build.stderr
    run = subprocess.run([str(output)], text=True, capture_output=True, timeout=30)
    assert run.returncode == 0, run.stdout + run.stderr
    result = json.loads(run.stdout)
    assert result['checks'] >= 40
    Path(os.environ['AGENT_OUT_DIR'], 'native-ui-cpu.json').write_text(json.dumps(result) + '\n')


def test_native_ui_refuses_held_or_partial_gif_streams():
    output = Path(os.environ['AGENT_OBJ_DIR']) / 'native-ui-gif'
    command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1',
               '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections', '-pthread',
               '-I' + str(RUNTIME / 'engine/include'),
               '-I' + str(RUNTIME / 'runtime/include'), '-I' + str(RUNTIME / 'runtime/src'), '-I' + str(ROOT/'native'),
               str(ROOT / 'tests/ui/native_ui_gif_cpu.cpp'), '-o', str(output)]
    if os.environ.get('AT1_UI_SANITIZE') == '1':
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie']
    build = subprocess.run(command, text=True, capture_output=True, timeout=90)
    assert build.returncode == 0, build.stdout + build.stderr
    run = subprocess.run([str(output)], text=True, capture_output=True, timeout=30)
    assert run.returncode == 0, run.stdout + run.stderr
    result = json.loads(run.stdout)
    assert result['checks'] == 13
    Path(os.environ['AGENT_OUT_DIR'], 'native-ui-gif.json').write_text(json.dumps(result) + '\n')


def test_native_ui_canonical_headers_have_one_owner():
    for name in ('at1_native_ui.hpp', 'at1_text_renderer.hpp'):
        assert (ROOT / 'native' / name).is_file()
        assert not (RUNTIME / 'runtime/include' / name).exists()
    assert (ROOT / 'native/at1_native_ui_bridge.hpp').is_file()
    assert not (RUNTIME / 'runtime/src/gs/gpu/at1_native_ui_bridge.hpp').exists()
    assert '${AT1_NATIVE_SOURCE_DIR}/at1_native_ui_bridge.hpp' in (RUNTIME / 'CMakeLists.txt').read_text()


def test_native_ui_pixel_stream_matches_dense_samples():
    output = Path(os.environ['AGENT_OBJ_DIR']) / 'native-ui-stream'
    command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1', '-g',
               '-Wall', '-Wextra', '-Werror', '-I' + str(ROOT / 'native'),
               str(ROOT / 'tests/ui/native_ui_stream_cpu.cpp'), '-o', str(output)]
    if os.environ.get('AT1_UI_SANITIZE') == '1':
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie']
    build = subprocess.run(command, text=True, capture_output=True, timeout=90)
    assert build.returncode == 0, build.stdout + build.stderr
    run = subprocess.run([str(output)], text=True, capture_output=True, timeout=30)
    assert run.returncode == 0, run.stdout + run.stderr
    result = json.loads(run.stdout)
    assert result['checks'] >= 360000
    Path(os.environ['AGENT_OUT_DIR'], 'native-ui-stream.json').write_text(json.dumps(result) + '\n')


def test_native_ui_owned_dense_submission():
    from rendering.presentation.test_gpu_present_ack import scope
    gpu = RUNTIME / 'runtime/src/gs/gpu/gpu.cpp'
    obj = Path(os.environ['AGENT_OBJ_DIR'])

    def slices(source):
        types = source[source.index('enum Pipeline {'):source.index('\n', source.index('enum Pipeline {'))] + '\n'
        types += source[source.index('constexpr std::uint32_t kParamStride ='):source.index('\n', source.index('constexpr std::uint32_t kParamStride ='))] + '\n'
        types += next(line for line in source.splitlines() if line.startswith('constexpr bool g_source_identity =')) + '\n'
        types += scope(source, 'struct Command {') + ';\n'
        types += scope(source, 'struct Arena {') + ' g_arena;\n'
        types += scope(source, 'struct ResidentTransfer {') + ';\n'
        types += scope(source, 'struct ResidentTextures {') + ' g_texture_resident;\n'
        types += next(line for line in source.splitlines() if line.startswith('std::uint64_t g_serial =')) + '\n'
        types += 'std::vector<Command> g_commands;\nstd::vector<std::array<std::uint32_t, kParamStride / 4>> g_param_records;\n'
        functions = '\n'.join(scope(source, signature) for signature in [
            'std::uint32_t push_params(', 'void dispatch_linear(',
            'std::uint32_t arena_append(', 'bool draw_native_ui('])
        return types, functions

    types, functions = slices(gpu.read_text())
    (obj / 'native_ui_submit_types.inc').write_text(types)
    (obj / 'native_ui_submit_functions.inc').write_text(functions)
    output = obj / 'native-ui-submission'
    command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1', '-g',
               '-Wall', '-Wextra', '-Werror', '-I' + str(ROOT / 'native'), '-I' + str(obj),
               '-I' + str(ROOT / 'tests/vendor/wgpu-native/include'),
               '-I' + str(RUNTIME / 'engine/include'),
               '-I' + str(RUNTIME / 'runtime/include'), '-I' + str(RUNTIME / 'runtime/src'),
               str(ROOT / 'tests/ui/native_ui_submission_cpu.cpp'), '-o', str(output)]
    if os.environ.get('AT1_UI_SANITIZE') == '1':
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie']
    build = subprocess.run(command, text=True, capture_output=True, timeout=90)
    assert build.returncode == 0, build.stdout + build.stderr
    run = subprocess.run([str(output)], text=True, capture_output=True, timeout=30)
    assert run.returncode == 0, run.stdout + run.stderr
    result = json.loads(run.stdout)
    assert result['checks'] >= 180
    assert slices(gpu.read_text()) == (types, functions), 'submission owner changed during acceptance'
    result['source_slice_sha256'] = hashlib.sha256((types + functions).encode()).hexdigest()
    Path(os.environ['AGENT_OUT_DIR'], 'native-ui-submission.json').write_text(json.dumps(result) + '\n')



def test_native_pc_page_dense_glyph_producer():
    """Actual PC-page C++ producer; admitted RAM/font/sink, not game/GDI."""
    output = Path(os.environ['AGENT_OBJ_DIR']) / 'native-pc-density'
    command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1', '-g',
               '-Wall', '-Wextra', '-Werror', '-ffunction-sections', '-fdata-sections',
               '-Wl,--gc-sections', '-pthread', '-I' + str(ROOT / 'native'), '-I' + str(RUNTIME / 'host'),
               '-I' + str(RUNTIME / 'runtime/include'), '-I' + str(RUNTIME / 'runtime/src'),
               str(ROOT / 'tests/ui/native_pc_density_cpu.cpp'), '-o', str(output)]
    if os.environ.get('AT1_UI_SANITIZE') == '1':
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie']
    build = subprocess.run(command, text=True, capture_output=True, timeout=90)
    assert build.returncode == 0, build.stdout + build.stderr
    run = subprocess.run([str(output)], text=True, capture_output=True, timeout=30)
    assert run.returncode == 0, run.stdout + run.stderr
    result = json.loads(run.stdout)
    assert result['density'] == 2 and result['logical_width'] == 432 and result['logical_height'] == 268
    Path(os.environ['AGENT_OUT_DIR'], 'native-pc-density.json').write_text(json.dumps(result) + '\n')


def test_native_ui_glyph_atlas_matches_cpu_painter():
    output = Path(os.environ['AGENT_OBJ_DIR']) / 'native-ui-atlas'
    command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1', '-g',
               '-Wall', '-Wextra', '-Werror', '-I' + str(ROOT / 'native'),
               str(ROOT / 'tests/ui/native_ui_atlas_cpu.cpp'), '-o', str(output)]
    if os.environ.get('AT1_UI_SANITIZE') == '1':
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie']
    build = subprocess.run(command, text=True, capture_output=True, timeout=90)
    assert build.returncode == 0, build.stdout + build.stderr
    run = subprocess.run([str(output)], text=True, capture_output=True, timeout=30)
    assert run.returncode == 0, run.stdout + run.stderr
    result = json.loads(run.stdout)
    assert result['checks'] >= 1200000
    Path(os.environ['AGENT_OUT_DIR'], 'native-ui-atlas.json').write_text(json.dumps(result) + '\n')
