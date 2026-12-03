import os
from pathlib import Path
import shlex
import subprocess


def test_asset_alpha_support_preserves_ordered_pixels(tmp_path):
    root = Path(__file__).resolve().parents[3]
    renderer = root / 'upstream/runtime/runtime'
    exe = tmp_path / 'qmap-alpha-support'
    command = shlex.split(os.environ.get('CXX', 'clang++')) + [
        '-std=c++20', '-O2', '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
        '-I' + str(renderer / 'include'), '-I' + str(renderer / 'src/render/gpu'),
        '-I' + str(root / 'upstream/runtime/engine/include'),
        str(Path(__file__).with_name('qmap_alpha_support_cpu.cpp')), '-o', str(exe),
    ]
    subprocess.run(command, check=True, timeout=90)
    subprocess.run([str(exe)], check=True, timeout=30)
