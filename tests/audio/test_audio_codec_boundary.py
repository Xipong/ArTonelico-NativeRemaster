"""Run the native codec's PCM and block-header vectors without a guest runtime."""
import os
from pathlib import Path
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[2]


def test_codec_without_guest_runtime(tmp_path):
    binary = tmp_path / 'codec'
    cmd = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O2',
           '-Wall', '-Wextra', '-Werror', '-I' + str(ROOT / 'native'),
           '-I' + str(ROOT / 'upstream/runtime/runtime/src/iop'),
           str(ROOT / 'tests/audio/audio_codec_cpu.cpp'),
           str(ROOT / 'upstream/runtime/runtime/src/iop/native_adx.cpp'), '-o', str(binary)]
    if os.environ.get('AT1_AUDIO_CODEC_SANITIZE') == '1':
        cmd += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie']
    subprocess.run(cmd, check=True)
    subprocess.run([binary], check=True)
