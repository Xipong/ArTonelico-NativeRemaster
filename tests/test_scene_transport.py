"""Owned native scene messages over the existing SPSC runtime rings (CPU only)."""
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


def run_cpu(tmp_path, fixture, source=None):
    out = tmp_path / fixture
    gs = RUNTIME / 'runtime/src/render'
    subprocess.run([
        os.environ.get('CXX', 'clang++'), '-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror',
        '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-pthread',
        '-I', RUNTIME / 'engine/include', '-I', RUNTIME / 'runtime/include', '-I', ROOT / 'native', '-I', gs, '-I', gs.parent,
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
