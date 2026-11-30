"""Retail material DMA reaches the same consumer after VU1 removal."""
import os
from pathlib import Path
import shlex
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[2]
RUNTIME = ROOT / 'upstream/runtime/runtime'


def test_native_material_source_transport(tmp_path, monkeypatch):
    generated, elf = os.environ.get('AT1_GENERATED'), os.environ.get('AT1_ELF')
    if not generated or not elf:
        pytest.skip('requires original AT1_GENERATED and AT1_ELF')
    monkeypatch.syspath_prepend(str(ROOT / 'tools'))
    import instrument_authored_effect_units as adapter

    adapter.authenticate_elf(Path(elf).read_bytes())
    original = (Path(generated) / adapter.HIP_SDK_UNIT).read_text()
    native = adapter.graph_unit(adapter.HIP_SDK_UNIT, original)
    scopes = (('flush', 0x32eb28, 0x32ec00), ('direct', 0x32f710, 0x32f830))
    for version, text in (('original', original), ('native', native)):
        for operation, first, last in scopes:
            (tmp_path / f'{version}_{operation}.inc').write_text(adapter.body(text, first, last))

    cxx = shlex.split(os.environ.get('CXX', 'clang++'))
    binary = tmp_path / 'native-vif1-source'
    subprocess.run(cxx + ['-std=c++20', '-O2', '-ffunction-sections', '-fdata-sections',
                   '-Wl,--gc-sections', '-pthread', '-I' + str(RUNTIME / 'include'),
                   '-I' + str(RUNTIME / 'src'), '-I' + str(RUNTIME.parent / 'engine/include'),
                   '-I' + str(ROOT / 'native'), '-I' + str(tmp_path),
                   str(ROOT / 'tests/runtime/native_vif1_source.cpp'),
                   *(str(RUNTIME / 'src' / name) for name in ('dmac.cpp', 'vif.cpp', 'gs/queue.cpp')),
                   '-o', str(binary)], check=True, timeout=120)
    subprocess.run([binary], check=True, timeout=30)
