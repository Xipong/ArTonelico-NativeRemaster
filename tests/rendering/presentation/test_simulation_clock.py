"""Deterministic production clock and real host integration, no game-FPS claim."""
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
    from cpp_source import scope
    host = (HOST / 'window.cpp').read_text()
    fixture = pathlib.Path(__file__).with_name('native_host_pacing_cpu.cpp').read_text()
    source = tmp_path / 'host-pacing.cpp'
    source.write_text(fixture.replace('/* PRODUCTION_PACE */', scope(host, 'void pace(')))
    binary = tmp_path / 'host-pacing'
    subprocess.run(['c++', '-std=c++20', '-Wall', '-Wextra', '-Werror',
                    '-I' + str(HOST), '-I' + str(HOST.parent / 'runtime/include'),
                    str(source), '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True, timeout=15)
