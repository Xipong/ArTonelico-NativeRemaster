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


def test_reset_and_state_boundaries_revoke_native_claims(tmp_path):
    from cpp_source import scope
    gif = (ROOT / 'upstream/runtime/runtime/src/gs/gif.cpp').read_text()
    fixture = Path(__file__).with_name('native_gif_lifecycle_cpu.cpp').read_text()
    fixture = fixture.replace('/* PATH_TYPE */', scope(gif, 'struct Path {') + ';')
    fixture = fixture.replace('/* LIFECYCLE */', '\n'.join(scope(gif, signature) for signature in (
        'void reset() {', 'void render_reset() {', 'void state(ps2::state::Stream &s) {')))
    source, binary = tmp_path / 'lifecycle.cpp', tmp_path / 'lifecycle'
    source.write_text(fixture)
    subprocess.run([os.environ.get('CXX', 'g++'), '-std=c++20', '-O1',
                    '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
                    '-I' + str(ROOT / 'native'), str(source), '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True, timeout=15,
                   env={**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0:halt_on_error=1'})
