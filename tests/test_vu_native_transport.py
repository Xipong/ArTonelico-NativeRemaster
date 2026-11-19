"""Actual queue/GIF/GS receiver corridor; synthetic receipts are an explicit boundary.

The separate original-VU fixture authenticates the producer. This test copies no
retail data and does not manufacture permission by changing producer checks.
"""
from pathlib import Path
import hashlib
import json
import os
import subprocess

from run_isolated_replay_linux import scope

ROOT = Path(__file__).resolve().parents[1]


def case(source, label):
    """An actual complete switch arm, including its checked value copy."""
    start = source.index(label)
    end = source.index('\n        case ', start + len(label)) if label.startswith('case queue::') else source.index('\n            case ', start + len(label))
    return source[start:end]


def test_actual_vu_native_transport(tmp_path):
    # An override supports integration against an immutable working snapshot;
    # normal CI always reads the production sources in this repository.
    source_root = Path(os.environ.get('AT1_VU_TRANSPORT_SOURCE_ROOT', ROOT))
    runtime = source_root / 'upstream/runtime/runtime'
    files = {name: runtime / path for name, path in {
        'gif': 'src/gs/gif.cpp', 'gs': 'src/gs/gs.cpp',
        'gpu': 'src/gs/gpu/gpu.cpp', 'system': 'src/system.cpp',
        'queue': 'src/gs/queue.cpp', 'queue_header': 'src/gs/queue.hpp',
        'gs_header': 'src/gs/gs.hpp', 'gif_header': 'src/gs/gif.hpp',
    }.items()}
    files['receipt_header'] = Path(os.environ.get(
        'AT1_VU_TRANSPORT_HEADER', runtime / 'include/at1_vu_visibility.hpp'))
    texts = {name: path.read_text() for name, path in files.items()}
    digest = lambda p: hashlib.sha256(p.read_bytes()).hexdigest()
    report = {'scope': 'actual owned queue/GIF/GS/GPU-call receiver; controlled synthetic Message and draw_impl boundary; not producer/gameplay',
              'inputs': {str(path): digest(path) for path in files.values()}, 'status': 'failed'}
    gif, gs = texts['gif'], texts['gs']
    fixture = (ROOT / 'tests/vu_native_transport_cpu.cpp').read_text()
    parts = {
        'GS': '\n'.join(scope(gs, sig) for sig in (
            'void kick(bool draw,', 'void vertex(', 'void write(std::uint32_t reg,',
            'void packed_one(', 'void write_packed(std::uint32_t reg,',
            'void write_packed_vu(', 'void write_packed_run(',
            'static void write_packed_generic(std::uint32_t reg, const Reg128 &q) {')),
        'GPU': '\n'.join(scope(texts['gpu'], sig) for sig in ('void draw(const State &st,', 'void draw_native_vu(')),
        'WALK': scope(gif, 'struct Path {') + ';\ntemplate<typename Sink>\n' + scope(gif, 'void walk(Path &p,'),
        'SINK': scope(gif, 'struct GsSink {') + ';',
        'TRANSPORT': '\n'.join(scope(gif, sig) for sig in (
            'void scan(Path &p,', 'bool hold_here()', 'void out(int path,',
            'std::uint32_t packet_length(', 'void release(bool only_one)',
            'bool native_ui_render_ready()', 'void render(int path,',
            'void end_runaway_kick(', 'void transfer(int path,',
            'void transfer_vu_visibility(', 'void render_vu_visibility(')),
        'VU_CASE': case(texts['system'], 'case gs::queue::kGifVuVisibility: {'),
        'RENDER_CASE': case(gs, 'case queue::kGifVuVisibility: {'),
    }
    for name, body in parts.items():
        marker = '/* ACTUAL_' + name + ' */'
        assert fixture.count(marker) == 1
        fixture = fixture.replace(marker, body)
    assert '/* ACTUAL_' not in fixture
    include = tmp_path / 'include'
    include.mkdir()
    (include / 'at1_vu_visibility.hpp').write_text(texts['receipt_header'])
    unit, binary = tmp_path / 'vu-native-transport.cpp', tmp_path / 'vu-native-transport'
    unit.write_text(fixture)
    command = ['g++', '-std=c++20', '-O1', '-g', '-mavx2', '-Wall', '-Wextra', '-Werror',
               '-Wno-misleading-indentation', '-DPS2_GPU', '-fsanitize=address,undefined',
               '-fno-sanitize-recover=all', '-no-pie',
               *['-I' + str(p) for p in (include, runtime / 'include', runtime / 'src')],
               str(unit), str(files['queue']), '-pthread', '-o', str(binary)]
    try:
        build = subprocess.run(command, text=True, capture_output=True, timeout=120)
        report['build'] = {'exit': build.returncode, 'output': build.stdout + build.stderr}
        assert build.returncode == 0, report['build']['output']
        run = subprocess.run([str(binary)], text=True, capture_output=True, timeout=60,
                             env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
        report['run'] = {'exit': run.returncode, 'output': run.stdout + run.stderr}
        assert run.returncode == 0, report['run']['output']
        assert 'PASS native VU transport' in run.stdout
        assert all(digest(Path(path)) == value for path, value in report['inputs'].items())
        report['status'] = 'passed'
        print(run.stdout)
    finally:
        (tmp_path / 'vu-native-transport.json').write_text(json.dumps(report, indent=2) + '\n')
