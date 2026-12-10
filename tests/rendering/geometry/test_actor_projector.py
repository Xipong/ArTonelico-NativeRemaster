"""Differential check against an optional authenticated retail AOT projector."""
import os
from pathlib import Path
import shlex
import subprocess
import sys

from native_compilation_fixture import compilation
from aot_stage import source_block

ROOT = Path(__file__).resolve().parents[3]


def test_native_actor_projector_matches_retail_aot(tmp_path):
    product = compilation('widescreen', raw=os.environ.get('AT1_WIDE_GENERATED'))
    source = product.original['unit_000A.cpp'].decode('ascii')
    (tmp_path / 'actor_projector_original.inc').write_text(source_block(source, 0x128f2c, 0x12903c))

    executable = tmp_path / ('actor-projector.exe' if sys.platform == 'win32' else 'actor-projector')
    command = [*shlex.split(os.environ.get('AT1_VISIBILITY_CXX') or os.environ.get('CXX', 'clang++')),
               '-std=c++20', '-O2', '-ffp-contract=off',
               '-I' + str(ROOT / 'native'),
               '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
               '-I' + str(ROOT / 'upstream/runtime/engine/include'),
               '-I' + str(tmp_path), str(ROOT / 'tests/rendering/geometry/actor_projector_cpu.cpp'),
               '-o', str(executable)]
    subprocess.run(command, check=True, timeout=120)
    run = subprocess.run([executable], capture_output=True, text=True, check=True, timeout=60)
    assert 'actor retail differential: 18000;' in run.stdout
