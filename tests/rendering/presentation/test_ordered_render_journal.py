"""Ordered command and source ownership without a GPU or game assets."""
from pathlib import Path
import re

from native_fixture_build import NativeProgram, SANITIZERS, WARNINGS, run_native, runtime_core

RUNTIME = Path('upstream/runtime/runtime')
QUEUE = RUNTIME / 'src/render/queue.cpp'
HERE = Path(__file__).parent
FLAGS = ('-O1', '-g1', *WARNINGS, '-pthread', *SANITIZERS)

test_ordered_render_journal = NativeProgram(
    (QUEUE, RUNTIME.parent / 'tests/render_queue_stress.cpp'),
    includes=(RUNTIME / 'include', RUNTIME / 'src', RUNTIME.parent / 'core/tests'), flags=FLAGS, compiler='g++',
).test(environment={'ASAN_OPTIONS': 'detect_leaks=1:halt_on_error=1'}, expect=('PASS',), timeout=90)

test_compact_screen_payload = NativeProgram(
    (QUEUE, HERE / 'compact_screen_payload_cpu.cpp'),
    includes=(RUNTIME / 'include', RUNTIME / 'src', RUNTIME.parent / 'engine/include', Path('native')),
    flags=FLAGS, compiler='g++',
).test(expect=('Compact ordered screen payload PASS',), timeout=20)

test_ui_raster_spool = NativeProgram(
    (runtime_core() / 'tests/async_raster_spool.cpp',), flags=FLAGS, compiler='g++',
).test(expect=('UI asynchronous raster spool PASS',), timeout=10)

test_capture_completion_owner = NativeProgram(
    (HERE / 'capture_completion_cpu.cpp',), includes=(RUNTIME / 'src/render/gpu',), flags=FLAGS, compiler='g++',
).test(expect=('Capture completion ownership PASS',), timeout=10)


def test_authored_effect_cutover(tmp_path):
    binary = NativeProgram(
        (QUEUE, 'tests/scene_transport_cpu.cpp'),
        includes=(RUNTIME / 'include', RUNTIME / 'src/render', RUNTIME.parent / 'engine/include'),
        flags=FLAGS, compiler='g++',
    ).build(tmp_path / 'scene-transport')
    for trace in ('0', '20'):
        run = run_native(binary, environment={'ASAN_OPTIONS': 'detect_leaks=0:halt_on_error=1',
                                              'AT1_HITCH_HISTORY_MS': trace})
        if trace == '0':
            assert not run.stdout
            continue
        def events(phase):
            return [(int(a), int(b)) for a, b in re.findall(
                rf'phase=hse-admission-{phase} route=\w+ frame=\d+ a=(\d+) b=(\d+)', run.stdout)]
        consumed = events('consume')
        assert len(consumed) == 5 and len(set(consumed)) == 5
        assert events('result') == [(ticket, status) for (ticket, _), status in zip(consumed, (2, 1, 3, 4, 2))]
