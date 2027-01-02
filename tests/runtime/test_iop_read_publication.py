"""Bounded compile/boundary smoke for the three production IOP read consumers."""
from dataclasses import replace
import json
import os
from native_fixture_build import NativeProgram, WARNINGS, SECTIONS, run_native


program = NativeProgram(
    ('tests/runtime/iop_read_publication_cpu.cpp', 'native/at1_movie_file.cpp',
     *(f'upstream/runtime/core/runtime/src/iop/{name}.cpp' for name in ('io', 'cdvd', 'cdvdfsv'))),
    includes=('native', 'upstream/runtime/runtime/include', 'upstream/runtime/runtime/src'),
    flags=('-O2', *WARNINGS, *SECTIONS, '-pthread'),
    link=('-Wl,--gc-sections',), compiler='g++', timeout=180,
)
if os.name == 'nt':
    # Discard unused IOP module loaders before COFF resolves their imports.
    program = replace(program, compiler='clang++', llvm_entry=program.sources[0],
                      sources=program.sources[1:])
iop_reads = program.fixture()


def test_named_movie_read_publication(iop_reads):
    result = run_native(iop_reads, 'movie', drop_prefixes=('PS2_',))
    report = json.loads(result.stdout)
    assert report['case'] == 'movie-read-publication' and report['checks'] > 0


def test_production_iop_read_publication_boundaries(iop_reads):
    for operation in ('restore', 'remount'):
        for route in ('cdvd', 'iop', 'ee', 'stream'):
            result = run_native(iop_reads, operation, route, drop_prefixes=('PS2_',))
            report = json.loads(result.stdout)
            assert report['case'] == 'iop-read-publication' and report['consumers'] == 3
            assert report['checks'] > 100
