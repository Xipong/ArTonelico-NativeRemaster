"""Deterministic production clock and real host integration, no game-FPS claim."""
import os
import pathlib
import subprocess

ROOT = pathlib.Path(__file__).resolve().parents[3]
HOST = ROOT / 'upstream/runtime/host'


def test_simulation_clock(tmp_path):
    binary = tmp_path / 'simulation-clock'
    subprocess.run(['c++', '-std=c++20', '-Wall', '-Wextra', '-Werror',
                    '-I' + str(HOST), str(ROOT / 'tests/rendering/presentation/simulation_clock_cpu.cpp'),
                    '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True)


def test_host_pacing_posts_sources_and_preserves_game_cadence(tmp_path):
    from sdl_host_build import build
    binary = tmp_path / 'host-pacing'
    build(binary, pathlib.Path(__file__).with_name('native_host_pacing_cpu.cpp'),
          HOST / 'stretch.cpp', wraps=['SDL_GetPerformanceCounter',
          'SDL_GetPerformanceFrequency', 'SDL_Delay', 'sched_yield'])
    for mode in ('clock', 'unlimited', 'audio', 'ceiling'):
        env = dict(os.environ, PS2_NO_LIMIT='1' if mode == 'unlimited' else '0',
                   PS2_PACE='audio' if mode == 'audio' else 'clock')
        subprocess.run([binary, mode], check=True, env=env, timeout=15)
