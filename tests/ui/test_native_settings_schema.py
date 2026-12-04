"""Native settings reject obsolete input and retain real menu transactions."""
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[2]


def test_retired_video_settings_and_real_menu_transaction(tmp_path):
    executable = tmp_path / 'settings-schema'
    subprocess.run([
        'g++', '-std=c++20', '-O1', '-Wall', '-Wextra', '-Werror',
        '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
        '-I' + str(ROOT / 'upstream/runtime/host'), '-I' + str(ROOT/'native'),
        str(ROOT / 'tests/ui/native_settings_schema_cpu.cpp'), '-o', str(executable),
    ], check=True, timeout=60)
    subprocess.run([str(executable), str(tmp_path)], check=True, timeout=10)
