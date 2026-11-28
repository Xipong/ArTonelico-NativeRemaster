"""Optional exact-retail differential for production Qmap entry owners."""
from pathlib import Path
import hashlib
import os
import re
import shlex
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[1]


def test_qmap_local_corner_intake_matches_retail(tmp_path):
    elf = os.environ.get('AT1_ELF')
    units = os.environ.get('AT1_GENERATED')
    if not elf or not units:
        pytest.skip('requires exact retail AT1_ELF and raw AT1_GENERATED')
    assert hashlib.sha256(Path(elf).read_bytes()).hexdigest() == (
        '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15')
    for name, unit, lo, hi, charge in (
        ('sprite', '0016', '0015BCB0', '0015BDC8', 70),
        ('quad', '0017', '0015C33C', '0015C4DC', 104),
    ):
        raw = (Path(units) / f'unit_{unit}.cpp').read_text()
        start, end = f'L_{lo}:\n', f'L_{hi}:\n'
        assert raw.count(start) == raw.count(end) == 1
        body = raw.split(start, 1)[1].split(end, 1)[0]
        assert body.endswith(f'    c.budget -= {charge};\n')
        assert not re.search(r'\b(?:goto|return)\b|prepare_source_corners', body)
        (tmp_path / f'retail_{name}_corner_source.inc').write_text(body)
    compiler = shlex.split(os.environ.get('CXX') or 'clang++')
    include = ROOT / 'upstream/runtime/runtime/include'
    exe = tmp_path / 'qmap-corner-source'
    subprocess.run([*compiler, '-std=c++20', '-O2', '-mavx2',
                    '-Wall', '-Wextra', '-Werror', f'-I{include}', f'-I{tmp_path}',
                    ROOT / 'tests/qmap_corner_source_cpu.cpp', '-o', exe],
                   check=True, timeout=90)
    result = subprocess.run([exe], text=True, capture_output=True, timeout=25)
    assert result.returncode == 0, result.stdout + result.stderr
    assert '8192 exact' in result.stdout
