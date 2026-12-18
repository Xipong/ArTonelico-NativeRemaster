"""Differential check against an optional authenticated retail AOT projector."""
import os
import sys

from native_compilation_fixture import compilation
from aot_stage import source_block

from native_fixture_build import NativeProgram, run_native
from rendering.geometry.geometry_probe import HERE, INCLUDES


def test_native_actor_projector_matches_retail_aot(tmp_path):
    product = compilation('widescreen', raw=os.environ.get('AT1_WIDE_GENERATED'))
    source = product.original['unit_000A.cpp'].decode('ascii')
    (tmp_path / 'actor_projector_original.inc').write_text(source_block(source, 0x128f2c, 0x12903c))

    executable = tmp_path / ('actor-projector.exe' if sys.platform == 'win32' else 'actor-projector')
    program = NativeProgram(
        (HERE / 'actor_projector_cpu.cpp',), (*INCLUDES, tmp_path), ('-O2', '-ffp-contract=off'),
        compiler=os.environ.get('AT1_VISIBILITY_CXX') or os.environ.get('CXX', 'clang++'), compiler_env=None,
    )
    run_native(program.build(executable), expect=('actor retail differential: 18000;',), timeout=60)
