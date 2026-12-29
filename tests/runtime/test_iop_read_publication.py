"""Bounded compile/boundary smoke for the three production IOP read consumers."""
import json
from native_fixture_build import NativeProgram, WARNINGS, SECTIONS, run_native


iop_reads = NativeProgram(
    ('tests/runtime/iop_read_publication_cpu.cpp', 'native/at1_movie_file.cpp',
     *(f'upstream/runtime/core/runtime/src/iop/{name}.cpp' for name in ('io', 'cdvd', 'cdvdfsv'))),
    includes=('native', 'upstream/runtime/runtime/include', 'upstream/runtime/runtime/src'),
    flags=('-O2', *WARNINGS, *SECTIONS, '-pthread'),
    link=('-Wl,--gc-sections',), compiler='g++', timeout=180,
).fixture()


def test_production_iop_read_publication_boundaries(iop_reads):
    for operation in ('restore', 'remount'):
        for route in ('cdvd', 'iop', 'ee', 'stream'):
            result = run_native(iop_reads, operation, route, drop_prefixes=('PS2_',))
            report = json.loads(result.stdout)
            assert report['case'] == 'iop-read-publication' and report['consumers'] == 3
            assert report['checks'] > 100
