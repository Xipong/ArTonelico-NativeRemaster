import os
from pathlib import Path
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[3]


def test_real_presentation_config(tmp_path):
    binary = tmp_path / 'presentation-config'
    subprocess.run([*shlex.split(os.environ.get('CXX', 'c++')), '-std=c++20',
                    '-Wall', '-Wextra', '-Werror', '-fsanitize=undefined',
                    '-fno-sanitize-recover=all', '-I' + str(ROOT / 'native'),
                    Path(__file__).with_name('presentation_config_cpu.cpp'),
                    '-o', binary], check=True, timeout=120)
    subprocess.run([binary, tmp_path / 'player.ini'], check=True, timeout=15)
