"""Compare HSE playback against the authenticated retail AOT functions."""

import os
from pathlib import Path
import shlex
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[3]


def test_playback_matches_retail(tmp_path, monkeypatch):
    aot, elf = os.environ.get('AT1_GENERATED'), os.environ.get('AT1_ELF')
    if not aot or not elf:
        pytest.skip('needs retail AOT and pinned ELF')
    monkeypatch.syspath_prepend(str(ROOT / 'tools'))
    from instrument_authored_effect_units import authenticate_elf
    from instrument_hse_timeline import PLAYBACK, block, transform

    authenticate_elf(Path(elf).read_bytes())
    source = (Path(aot) / 'unit_0009.cpp').read_bytes().decode('ascii')
    snippets = [block(source, start, end, pin) for start, end, _, pin in PLAYBACK]
    replaced = transform('unit_0009.cpp', source)
    assert all(f'Action::{action}' in replaced for _, _, action, _ in PLAYBACK)
    (tmp_path / 'hse_playback_original.inc').write_text(''.join(snippets), encoding='ascii')

    executable = tmp_path / 'hse_timeline'
    subprocess.run([*shlex.split(os.environ.get('CXX', 'clang++')),
                    '-std=c++20', '-O2', '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                    '-I' + str(ROOT / 'native'), '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
                    '-I' + str(ROOT / 'upstream/runtime/engine/include'),
                    '-I' + str(tmp_path), str(Path(__file__).with_name('hse_timeline_cpu.cpp')),
                    '-o', str(executable)], check=True, timeout=120)
    result = subprocess.run([executable], capture_output=True, text=True, timeout=60)
    assert result.returncode == 0, result.stderr
    assert 'HSE timeline: 24000 retail transitions' in result.stdout
