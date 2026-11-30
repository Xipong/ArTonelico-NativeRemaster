from pathlib import Path
import os
import shlex
import subprocess
from cpp_source import scope
ROOT=Path(__file__).resolve().parents[1]
def test_refresh_settings_transaction(tmp_path):
    binary=tmp_path/'refresh-settings'
    subprocess.run(['c++','-std=c++20','-Wall','-Wextra','-Werror',
                    '-I'+str(ROOT/'upstream/runtime/host'),'-I'+str(ROOT/'native'),
                    str(ROOT/'tests/refresh_settings_cpu.cpp'),'-o',str(binary)],check=True)
    subprocess.run([str(binary),str(tmp_path/'settings/player.ini')],check=True)


def test_host_settings_actions_preserve_live_state_until_apply(tmp_path):
    """Execute host actions with an SDL boundary, including monitor moves/failure."""
    host = (ROOT/'upstream/runtime/host/window.cpp').read_text()
    fixture = (ROOT/'tests/refresh_settings_host.cpp').read_text()
    fixture = fixture.replace('/* HOST_ACTIONS */', '\n'.join(scope(host, signature) for signature in (
        'bool edit_player_setting(', 'void toggle_fullscreen()')))
    unit, binary = tmp_path/'host-settings.cpp', tmp_path/'host-settings'
    unit.write_text(fixture)
    subprocess.run([*shlex.split(os.environ.get('CXX', 'c++')), '-std=c++20',
                    '-Wall', '-Wextra', '-Werror', '-I'+str(ROOT/'upstream/runtime/host'),
                    '-I'+str(ROOT/'native'), str(unit), '-o', str(binary)], check=True)
    subprocess.run([str(binary), str(tmp_path/'host/player.ini')], check=True, timeout=15)
