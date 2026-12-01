"""Bounded opt-in source encounter diagnostics."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import os
import subprocess

ROOT = Path(__file__).resolve().parents[2]




def test_encounter_source_trace_is_opt_in_and_bounded(tmp_path):
    source = tmp_path / 'encounter-qa.cpp'
    source.write_text(
        '#include "at1_encounter_hud_qa.hpp"\n'
        '#include <initializer_list>\n'
        'int main() {\n'
        '  for (unsigned frame : {76u,77u,78u})\n'
        '    at1::encounter_hud_qa::admitted(frame,7,16,3);\n'
        '}\n')
    binary = tmp_path / 'encounter-qa'
    subprocess.run(['g++', '-std=c++20', '-Werror', '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
                    str(source), '-o', str(binary)], check=True, timeout=45)
    env = {k: v for k, v in os.environ.items() if k != 'AT1_QA_ENCOUNTER_SOURCE'}
    ordinary = subprocess.run([str(binary)], capture_output=True, text=True, env=env, check=True, timeout=5)
    assert ordinary.stderr == ''
    trace = subprocess.run([str(binary)], capture_output=True, text=True,
                           env={**env, 'AT1_QA_ENCOUNTER_SOURCE': '77:77'}, check=True, timeout=5)
    assert trace.stderr.splitlines() == [
        '[native-hud-encounter] armed=77:77',
        '[native-hud-encounter] frame=77 epoch=7 owner=00000010 submitted=1 primitives=3',
    ]
