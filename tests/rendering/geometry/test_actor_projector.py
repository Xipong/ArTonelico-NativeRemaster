"""Differential check against an optional authenticated retail AOT projector."""
import os
from pathlib import Path
import shlex
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[3]


def test_native_actor_projector_matches_retail_aot(tmp_path, monkeypatch):
    generated = os.environ.get('AT1_WIDE_GENERATED') or os.environ.get('AT1_GENERATED')
    elf = os.environ.get('AT1_ELF')
    if not generated or not elf:
        pytest.skip('needs AT1_ELF and original AT1_WIDE_GENERATED (or AT1_GENERATED)')
    monkeypatch.syspath_prepend(str(ROOT / 'tools'))
    import instrument_authored_effect_units as adapter

    adapter.authenticate_elf(Path(elf).read_bytes())
    source = (Path(generated) / 'unit_000A.cpp').read_bytes().decode('ascii')
    adapter.authenticate_projected_hse('unit_000A.cpp', source)
    cut = adapter.replace_actor_projector(source)
    assert cut.count('at1_scene_lists::project_actor(') == 3
    assert 'L_00128FC0:' not in cut
    (tmp_path / 'actor_projector_original.inc').write_text(adapter.body(source, 0x128f2c, 0x12903c))

    executable = tmp_path / ('actor-projector.exe' if sys.platform == 'win32' else 'actor-projector')
    command = [*shlex.split(os.environ.get('AT1_VISIBILITY_CXX') or os.environ.get('CXX', 'clang++')),
               '-std=c++20', '-O2', '-ffp-contract=off',
               '-I' + str(ROOT / 'native'),
               '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
               '-I' + str(tmp_path), str(ROOT / 'tests/rendering/geometry/actor_projector_cpu.cpp'),
               '-o', str(executable)]
    subprocess.run(command, check=True, timeout=120)
    run = subprocess.run([executable], capture_output=True, text=True, check=True, timeout=60)
    assert 'actor retail differential: 18000;' in run.stdout
