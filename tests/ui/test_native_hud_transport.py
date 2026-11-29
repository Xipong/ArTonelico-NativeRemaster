"""Real DMA/GIF owners with immutable HUD endpoint provenance and original fallback."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import os
import subprocess

ROOT = Path(__file__).resolve().parents[2]


def test_native_hud_transport(tmp_path):
    from test_native_packet_transport import production_transport_source

    (tmp_path / 'native_packet_transport_runtime.hpp').write_text(production_transport_source())
    binary = tmp_path / 'native-hud-transport'
    built = subprocess.run([
        'g++', '-std=c++20', '-DPS2_GPU', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
        '-Wno-unused-function', '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
        '-I' + str(tmp_path), '-I' + str(ROOT / 'native'),
        '-I' + str(ROOT / 'upstream/runtime/engine/include'),
        '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
        '-I' + str(ROOT / 'upstream/runtime/runtime/src'),
        str(ROOT / 'tests/ui/native_hud_transport_cpu.cpp'), '-o', str(binary),
    ], capture_output=True, text=True, timeout=90)
    assert built.returncode == 0, built.stdout + built.stderr
    run = subprocess.run([str(binary)], capture_output=True, text=True, timeout=60,
                         env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
    assert run.returncode == 0, run.stdout + run.stderr
    assert 'NATIVE_HUD_TRANSPORT PASS' in run.stdout
    print(run.stdout.strip())


def test_encounter_retirement_trace_is_opt_in_and_bounded(tmp_path):
    source = tmp_path / 'encounter-qa.cpp'
    source.write_text(
        '#include "at1_encounter_hud_qa.hpp"\n'
        '#include <initializer_list>\n'
        'int main() {\n'
        '  for (unsigned frame : {76u,77u,78u})\n'
        '    at1::encounter_hud_qa::retired(frame,7,16,2,0x010a008cu);\n'
        '}\n')
    binary = tmp_path / 'encounter-qa'
    subprocess.run(['g++', '-std=c++20', '-Werror', '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
                    str(source), '-o', str(binary)], check=True, timeout=45)
    env = {k: v for k, v in os.environ.items() if k != 'AT1_QA_ENCOUNTER_KICKS'}
    ordinary = subprocess.run([str(binary)], capture_output=True, text=True, env=env, check=True, timeout=5)
    assert ordinary.stderr == ''
    trace = subprocess.run([str(binary)], capture_output=True, text=True,
                           env={**env, 'AT1_QA_ENCOUNTER_KICKS': '77:77'}, check=True, timeout=5)
    assert trace.stderr.splitlines() == [
        '[native-hud-encounter] armed=77:77',
        '[native-hud-encounter] frame=77 epoch=7 owner=00000010 part=2 retired_kicks=1 gs_frame=10a008c',
    ]
