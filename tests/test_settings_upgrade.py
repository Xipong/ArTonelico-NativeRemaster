"""Old native/PCSX2 settings can upgrade without selecting a retired renderer."""
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def test_retired_video_settings_and_real_menu_transaction(tmp_path):
    executable = tmp_path / 'settings-upgrade'
    subprocess.run([
        'g++', '-std=c++20', '-O1', '-Wall', '-Wextra', '-Werror',
        '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
        '-I' + str(ROOT / 'upstream/runtime/host'),
        str(ROOT / 'tests/native_settings_upgrade_cpu.cpp'), '-o', str(executable),
    ], check=True, timeout=60)
    subprocess.run([str(executable), str(tmp_path)], check=True, timeout=10)

