"""Packet-free, read-only AT_ENCOUNT source contract, not a renderer acceptance."""
from pathlib import Path
import os
import shlex
import subprocess

ROOT=Path(__file__).resolve().parents[1]


def test_prepared_encounter_source(tmp_path):
    include = ROOT / 'upstream/runtime/runtime/include'
    program = tmp_path / 'encounter-source'
    subprocess.run([
        *shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1', '-g',
        '-Wall', '-Wextra', '-Werror', '-Wno-misleading-indentation',
        '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
        '-I' + str(ROOT / 'native'), '-I' + str(include),
        str(ROOT / 'tests/encounter_source_cpu.cpp'), str(ROOT / 'native/at1_encounter_gauge.cpp'),
        '-o', str(program),
    ], check=True, timeout=120)
    result = subprocess.run([str(program)], check=True, capture_output=True, text=True, timeout=60,
                            env={**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0'})
    assert '101 prepared encounter inputs + 14 atomic refusal cases' in result.stdout


def test_encounter_source_mirrors():
    for path, name in [('include', 'at1_encounter_gauge.hpp'), ('src', 'at1_encounter_gauge.cpp')]:
        assert (ROOT / 'native' / name).read_bytes() == (
            ROOT / 'upstream/runtime/runtime' / path / name).read_bytes()
