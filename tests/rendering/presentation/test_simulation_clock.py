"""Deterministic production clock and real host integration, no game-FPS claim."""
import os
import pathlib
import subprocess

ROOT = pathlib.Path(__file__).resolve().parents[3]
HOST = ROOT / 'upstream/runtime/host'


def test_host_pacing_posts_sources_and_preserves_game_cadence(tmp_path):
    from sdl_host_build import build
    binary = tmp_path / 'host-pacing'
    build(binary, pathlib.Path(__file__).with_name('native_host_pacing_cpu.cpp'),
          HOST.parent / 'core/host/window/pacing.cpp', HOST.parent / 'core/host/window/audio.cpp',
          HOST.parent / 'core/host/stretch.cpp', wraps=['SDL_GetPerformanceCounter',
          'SDL_GetPerformanceFrequency', 'SDL_Delay', 'sched_yield'])
    for mode in ('clock', 'unlimited', 'ceiling', 'stretched-ceiling'):
        env = dict(os.environ, PS2_NO_LIMIT='1' if mode == 'unlimited' else '0')
        subprocess.run([binary, mode], check=True, env=env, timeout=15)
