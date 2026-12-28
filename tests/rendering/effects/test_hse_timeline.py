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
    from aot_stage import source_block
    from native_effect_plan import HSE_PLAYBACK
    from native_compilation_fixture import compilation

    first, last = HSE_PLAYBACK[0][0], HSE_PLAYBACK[-1][1]
    unit = 'unit_0009.cpp'
    product = compilation('authored_effect', raw=aot, elf=elf)
    stock = source_block(product.original[unit].decode('ascii'), first, last)
    native = source_block(product.files[unit].decode('ascii'), first, last)
    (tmp_path / 'hse_playback_original.inc').write_text(stock, encoding='ascii')
    entries = ''.join(f'case {i}:goto L_{pc:08X};' for i, (pc, _, _) in enumerate(HSE_PLAYBACK))
    (tmp_path / 'hse_playback_native.inc').write_text(
        f'switch(entry){{{entries} default: __builtin_trap();}}\n'+native,
        encoding='ascii')

    executable = tmp_path / 'hse_timeline'
    subprocess.run([*shlex.split(os.environ.get('CXX', 'clang++')),
                    '-std=c++20', '-O2', '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                    '-I' + str(ROOT / 'native'), '-I' + str(ROOT / 'upstream/runtime/runtime/include'), '-I' + str(ROOT / 'upstream/runtime/core/runtime/include'),
                    '-I' + str(ROOT / 'upstream/runtime/engine/include'), '-I' + str(ROOT / 'upstream/runtime/core/engine/include'),
                    '-I' + str(tmp_path), str(Path(__file__).with_name('hse_timeline_cpu.cpp')),
                    '-o', str(executable)], check=True, timeout=120)
    result = subprocess.run([executable], capture_output=True, text=True, timeout=60)
    assert result.returncode == 0, result.stderr
    assert 'HSE timeline: 24000 retail transitions' in result.stdout
