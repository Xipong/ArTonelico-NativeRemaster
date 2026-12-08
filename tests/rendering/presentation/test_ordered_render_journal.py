"""Ordered command and source ownership without a GPU or game assets."""
import os
from pathlib import Path
import re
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


def test_ui_raster_spool(tmp_path):
    binary = tmp_path / 'ui-raster-spool'
    command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20',
               '-O1', '-g1', '-Wall', '-Wextra', '-Werror', '-pthread',
               '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
               '-I' + str(RUNTIME / 'src'),
               str(Path(__file__).with_name('ui_raster_spool_cpu.cpp')),
               '-o', str(binary)]
    build = subprocess.run(command, capture_output=True, text=True, timeout=120)
    assert build.returncode == 0, build.stdout + build.stderr
    run = subprocess.run([binary], capture_output=True, text=True, timeout=10)
    assert run.returncode == 0, run.stdout + run.stderr
    assert 'UI asynchronous raster spool PASS' in run.stdout

def test_capture_completion_owner(tmp_path):
    binary = tmp_path / 'capture-completion'
    command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20',
               '-O1', '-g1', '-Wall', '-Wextra', '-Werror', '-pthread',
               '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
               '-I' + str(RUNTIME / 'src/render/gpu'),
               str(Path(__file__).with_name('capture_completion_cpu.cpp')),
               '-o', str(binary)]
    build = subprocess.run(command, capture_output=True, text=True, timeout=120)
    assert build.returncode == 0, build.stdout + build.stderr
    run = subprocess.run([binary], capture_output=True, text=True, timeout=10)
    assert run.returncode == 0, run.stdout + run.stderr
    assert 'Capture completion ownership PASS' in run.stdout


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
    env = dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1')
    for trace in ('0', '20'):
        run = subprocess.run([binary], capture_output=True, text=True, timeout=30,
                             env=dict(env, AT1_HITCH_HISTORY_MS=trace))
        assert run.returncode == 0, run.stdout + run.stderr
        if trace == '0':
            assert not run.stdout
            continue
        def events(phase):
            return [(int(a), int(b)) for a, b in re.findall(
                rf'phase=hse-admission-{phase} route=\w+ frame=\d+ a=(\d+) b=(\d+)', run.stdout)]
        consumed = events('consume')
        assert len(consumed) == 5 and len(set(consumed)) == 5
        assert events('result') == [(ticket, status) for (ticket, _), status in zip(consumed, (2, 1, 3, 4, 2))]
