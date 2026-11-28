"""Actual GIF walker: whole-packet native seam preserves parsing and fallback."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

import os
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[3]


def test_actual_gif_consumer_boundary():
    from rendering.presentation.test_gpu_present_ack import scope
    gif = (ROOT / 'upstream/runtime/runtime/src/gs/gif.cpp').read_text()
    body = scope(gif, 'struct Path {') + ';\n'
    body += 'template<typename Sink>\n' + scope(gif, 'void walk(Path &p,')
    method = scope(gif, 'unsigned native_packet(const std::uint8_t *data,')
    source = (ROOT / 'tests/rendering/source_memory/native_gif_consumer_cpu.cpp').read_text()
    source = source.replace('/* ACTUAL_WALK */', body).replace('/* ACTUAL_CLAIM */', method)
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        (tmp / 'test.cpp').write_text(source)
        built = subprocess.run(['g++', '-std=c++20','-I'+str(ROOT/'upstream/runtime/engine/include'), '-O1', '-g', '-Wall', '-Wextra', '-Werror',
            '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
            '-I'+str(ROOT/'native'), '-I'+str(ROOT/'upstream/runtime/runtime/include'),
            str(tmp/'test.cpp'), '-o', str(tmp/'test')], capture_output=True, text=True, timeout=90)
        assert built.returncode == 0, built.stdout + built.stderr
        run = subprocess.run([str(tmp/'test')], capture_output=True, text=True, timeout=30,
                             env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
        assert run.returncode == 0, run.stdout + run.stderr
        print(run.stdout)
    # All persistence/reset boundaries invalidate the optional host claims, but
    # serialization remains byte-for-byte the original format.
    for signature in ('void reset() {', 'void render_reset() {', 'void state(ps2::state::Stream &s) {'):
        assert 'packet_consumer::invalidate();' in scope(gif, signature)
