"""Ordered command and source ownership without a GPU or game assets."""
import os
from pathlib import Path
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[3]
RUNTIME = ROOT / 'upstream/runtime/runtime'


def test_ordered_render_journal(tmp_path):
    binary = tmp_path / 'render-journal'
    command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20',
               '-O1', '-g1', '-Wall', '-Wextra', '-Werror', '-pthread',
               '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
               '-I' + str(RUNTIME / 'include'), '-I' + str(RUNTIME / 'src'),
               str(RUNTIME / 'src/render/queue.cpp'),
               str(RUNTIME.parent / 'tests/render_queue_stress.cpp'),
               '-o', str(binary)]
    build = subprocess.run(command, capture_output=True, text=True, timeout=120)
    assert build.returncode == 0, build.stdout + build.stderr
    run = subprocess.run([binary], capture_output=True, text=True, timeout=90,
                         env=dict(os.environ, ASAN_OPTIONS='detect_leaks=1:halt_on_error=1'))
    assert run.returncode == 0, run.stdout + run.stderr
    assert 'PASS' in run.stdout


def test_ui_payload_budget(tmp_path):
    binary = tmp_path / 'ui-payload-budget'
    command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20',
               '-O1', '-g1', '-Wall', '-Wextra', '-Werror', '-pthread',
               '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
               '-I' + str(RUNTIME / 'src'),
               str(Path(__file__).with_name('ui_payload_budget_cpu.cpp')),
               '-o', str(binary)]
    build = subprocess.run(command, capture_output=True, text=True, timeout=120)
    assert build.returncode == 0, build.stdout + build.stderr
    run = subprocess.run([binary], capture_output=True, text=True, timeout=10)
    assert run.returncode == 0, run.stdout + run.stderr
    assert 'UI retained payload budget PASS' in run.stdout


def test_authored_effect_cutover(tmp_path):
    binary = tmp_path / 'scene-transport'
    command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20',
               '-O1', '-g1', '-Wall', '-Wextra', '-Werror', '-pthread',
               '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
               '-I' + str(RUNTIME / 'include'), '-I' + str(RUNTIME / 'src/render'),
               '-I' + str(RUNTIME.parent / 'engine/include'),
               str(RUNTIME / 'src/render/queue.cpp'),
               str(ROOT / 'tests/scene_transport_cpu.cpp'), '-o', str(binary)]
    build = subprocess.run(command, capture_output=True, text=True, timeout=120)
    assert build.returncode == 0, build.stdout + build.stderr
    run = subprocess.run([binary], capture_output=True, text=True, timeout=30,
                         env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
    assert run.returncode == 0, run.stdout + run.stderr
