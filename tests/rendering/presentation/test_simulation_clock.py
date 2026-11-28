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


def test_real_pace_boundary():
    text = (HOST / 'window.cpp').read_text()
    pace = text.split('void pace(const TimedSourcePost *staged = nullptr) {', 1)[1].split('\ndouble process_cpu_seconds()', 1)[0]
    assert pace.count('wait_clock(period, frequency);') == 2
    assert 'g_simulation_clock.deadline(SDL_GetPerformanceCounter(), period)' in pace
    assert 'if (staged) staged->post(target, frequency);\n        wait_until(target);' in pace
    assert 'g_last' not in '\n'.join(line.split('//')[0] for line in pace.splitlines())
    assert 'presentation' not in pace
    assert 'host_simulation::Clock::steered_period(' in pace
    assert 'host_simulation::Clock::period(frequency, ps2::g_options.pal)' in pace
    assert 'g_simulation_clock.pacing(' in pace
    assert 'ps2::g_options.pal ? 50' not in pace
    assert text.count('g_simulation_clock.reset();') == 2


def test_refresh_detection_only_edits_draft():
    text = (HOST / 'window.cpp').read_text()
    edit = text.split('else if (command == Command::fps) {', 1)[1].split('else if (command == Command::cursor)', 1)[0]
    assert 'SDL_GetWindowDisplayIndex(g_window)' in edit
    assert 'SDL_GetCurrentDisplayMode(display,&mode)==0' in edit
    assert 'host_presentation::rates_for_display' in edit
    assert 'g_settings.draft.fps=host_settings::cycle' in edit
    assert 'boundary.configure' not in edit
    assert 'g_settings.current' not in edit
