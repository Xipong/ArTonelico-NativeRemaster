"""Owned native scene messages over the SPSC render queue (CPU only)."""
import os
from pathlib import Path
import subprocess

from cpp_source import scope

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'upstream/runtime'


def test_scene_transport_cpu(tmp_path):
    run_cpu(tmp_path, 'scene_transport_cpu')


def test_required_world_stream_credits_and_order(tmp_path):
    run_cpu(tmp_path, 'world_stream_cpu')


def test_render_barriers_wait_for_the_owner(tmp_path):
    owner = (RUNTIME / 'runtime/src/render/renderer.cpp').read_text()
    counters = ('g_flush_done{', 'g_flush_error;', 'g_state_done{', 'g_state_error;')
    completion = [line for line in owner.splitlines() if any(token in line for token in counters)
                  and line.endswith(';') and 'std::' in line and '(' not in line]
    functions = [scope(owner, signature) for signature in (
        'static void wait_gpu_idle(', 'static void serve_flush(', 'void flush_and_wait(',
        'void serve_state(const void *payload) {', 'void state(ps2::state::Stream &s) {')]
    cases = owner[owner.index('case queue::kState:'):owner.index('case queue::kNativeDialogue:')]
    source = (ROOT / 'tests/render_barriers_cpu.cpp').read_text()
    source = source.replace('/* CONTROL_OWNER */', '\n'.join(completion + functions))
    source = source.replace('/* CONTROL_DISPATCH */', cases)
    unit = tmp_path / 'render_barriers.cpp'
    unit.write_text(source)
    run_cpu(tmp_path, 'render_barriers', unit)


def run_cpu(tmp_path, fixture, source=None):
    out = tmp_path / fixture
    gs = RUNTIME / 'runtime/src/render'
    subprocess.run([
        os.environ.get('CXX', 'clang++'), '-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror',
        '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-pthread',
        '-I', RUNTIME / 'engine/include', '-I', RUNTIME / 'runtime/include',
        '-I', RUNTIME / 'host',
        '-I', ROOT / 'native', '-I', ROOT / 'native/hal/include', '-I', gs, '-I', gs.parent,
        source or ROOT / f'tests/{fixture}.cpp', gs / 'queue.cpp', '-o', out,
    ], check=True, timeout=45)
    subprocess.run([out], check=True, timeout=20)


def test_world_scene_transport_backlog(tmp_path):
    gs = RUNTIME / 'runtime/src/render'
    owner = (gs / 'renderer.cpp').read_text()
    world_work = owner[owner.index('struct FieldPlacementRun'):owner.index('// Saving resolves native UV history')]
    material = '\n'.join(scope(owner, entry) for entry in (
        'bool valid_native_display(', 'bool submit_native_display(',
        'bool submit_world_material(', 'void retire_world_geometry('))
    capture = owner[owner.index('struct NativeCaptureRequest'):owner.index('bool valid_native_display(')]
    scene_start = owner.index('case queue::kWorldScene:')
    uv_request = owner.index('case queue::kWorldUvResolve:', scene_start)
    retire_start = owner.index('case queue::kWorldRetire:', uv_request)
    gs_branch = owner[scene_start:uv_request] + owner[retire_start:owner.index('case queue::kAuthoredScene:', retire_start)]
    capture_gs = owner.index('case queue::kNativeCapture:')
    gs_branch += owner[capture_gs:owner.index('break;', capture_gs) + len('break;')]
    world_work=world_work.replace('bool submit_screen(', '[[maybe_unused]] bool submit_screen(')
    source = (ROOT / 'tests/world_scene_transport_cpu.cpp').read_text()
    source = source.replace('/* WORLD_OWNER */', world_work + material + capture)
    source = source.replace('/* GS_WORLD */', gs_branch)
    unit = tmp_path / 'world_scene_transport.cpp'
    unit.write_text(source)
    run_cpu(tmp_path, 'world_scene_transport', unit)
