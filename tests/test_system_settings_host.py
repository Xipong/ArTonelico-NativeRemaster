"""Exact production host bridge; mock SDL/transport, real settings persistence."""
from pathlib import Path
import os
import shlex
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def test_original_system_page_host_transaction(tmp_path):
    source = (ROOT / 'upstream/runtime/host/window.cpp').read_text()
    begin = source.index('bool edit_player_setting(')
    end = source.index('void toggle_fullscreen()', begin)
    (tmp_path / 'system-settings-owner.inc').write_text(source[begin:end])
    binary = tmp_path / 'system-settings-host'
    compiler = shlex.split(os.environ.get('CXX') or shutil.which('c++') or '')
    assert compiler, 'C++20 compiler required'
    result = subprocess.run(compiler + ['-std=c++20', '-Wall', '-Wextra', '-Werror',
        '-I' + str(tmp_path), '-I' + str(ROOT / 'native'),
        '-I' + str(ROOT / 'upstream/runtime/host'),
        '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
        str(ROOT / 'tests/system_settings_host_cpu.cpp'), '-o', str(binary)],
        capture_output=True, text=True, timeout=120)
    assert result.returncode == 0, result.stdout + result.stderr
    result = subprocess.run([str(binary), str(tmp_path)], capture_output=True, text=True, timeout=30)
    assert result.returncode == 0, result.stdout + result.stderr
    assert 'PASS actual host bridge' in result.stdout


def test_system_bridge_runs_on_host_and_all_load_inputs_invalidate_transaction():
    source = (ROOT / 'upstream/runtime/host/window.cpp').read_text()
    poll = source.split('void poll() {', 1)[1].split('void show_pixels(', 1)[0]
    assert 'service_system_settings();' in poll
    assert source.count('ps2::quick_request(') == 1
    assert 'if (key == ps2::QuickKey::load && !reset_system_settings()) return;' in source
    assert 'if (!reset_system_settings()) return;' in source.split('void open_menu(', 1)[1].split('void close_menu(', 1)[0]
    command = source.split('void menu_command(', 1)[1].split('bool is_help_key(', 1)[0]
    assert 'edit_player_setting(c, step)' in command
    assert 'g_settings.draft.fps=' not in command
