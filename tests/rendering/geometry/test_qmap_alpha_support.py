import os
from pathlib import Path
import shlex
import subprocess


def test_asset_alpha_support_preserves_ordered_pixels(tmp_path):
    root = Path(__file__).resolve().parents[3]
    renderer = root / 'upstream/runtime/runtime'
    owner = (renderer / 'src/render/gpu/hwdraw.cpp').read_text(encoding='utf-8')
    start = owner.index('    unsigned paint(NativePassCommands &commands) const {', owner.index('struct WorldPaint {'))
    end = owner.index('\n};', start)
    (tmp_path / 'qmap_world_paint.inc').write_text(owner[start:end]+'\n',encoding='utf-8')
    exe = tmp_path / 'qmap-alpha-support'
    command = shlex.split(os.environ.get('CXX', 'clang++')) + [
        '-std=c++20', '-O2', '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
        '-I' + str(renderer / 'include'), '-I' + str(renderer / 'src/render/gpu'),
        '-I' + str(root / 'upstream/runtime/engine/include'),
        '-I' + str(tmp_path),
        str(Path(__file__).with_name('qmap_alpha_support_cpu.cpp')), '-o', str(exe),
    ]
    subprocess.run(command, check=True, timeout=90)
    subprocess.run([str(exe)], check=True, timeout=30)
