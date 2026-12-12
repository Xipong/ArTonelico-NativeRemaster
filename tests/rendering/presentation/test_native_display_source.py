"""Real source bank author, retired SDK publication and native surface lifetimes."""
from pathlib import Path
import re

import pytest

from aot_slices import entry_pc_function, pc_function
from native_compilation_fixture import assert_raw_mutations_rejected, planned_sources
from aot_stage import source_block as block
from native_graphics_plan import DISPLAY_SCOPES
from retail_render_probe import build_probe, check_case, retail_inputs


def extract(raw, elf, out):
    compiled = planned_sources(raw, elf, ('resource',), output=out.parent)
    sources = {name: (raw/name).read_bytes() for name in {row[0] for row in DISPLAY_SCOPES}}
    main = block(sources['unit_0001.cpp'].decode(), 0x106320, 0x10694c)
    sdk = sources['unit_008F.cpp'].decode()
    original = '\n'.join(block(sdk, first, last) for first, last in (
        (0x33cff0, 0x33d190), (0x33d2a8, 0x33d9d0), (0x33ec78, 0x33f350)))
    native = block(compiled['unit_008F.cpp'], 0x33ef60, 0x33efc0)
    descriptor_source = sources['unit_0003.cpp'].decode()
    descriptor = block(descriptor_source, 0x10d1ec, 0x10d3b4)
    native_descriptor = block(compiled['unit_0003.cpp'], 0x10d1ec, 0x10d3b4)
    dimensions = block((raw/'unit_0002.cpp').read_text(), 0x109f70, 0x10a064)
    callees = sorted(set(re.findall(r'\b(unit_[0-9A-F]{4})\(c,', main+original+descriptor+dimensions)))
    lines = ['#include "at1_display_bindings.hpp"', 'namespace proof {']
    lines += [f'void {name}(ps2::Cpu&,unsigned,unsigned);' for name in callees]
    lines += ['}', 'namespace oracle { using namespace ps2;using namespace proof;']
    for name, body in (('main_run', main), ('sdk_run', original), ('native_run', native),
                       ('descriptor_run', descriptor), ('native_descriptor_run', native_descriptor),
                       ('dimensions_run', dimensions)):
        lines += pc_function(name, body, 'throw std::runtime_error("unexpected oracle entry");')
    lines += ['}', 'namespace proof {']
    lines += entry_pc_function('sdk_pc', sdk, 'return 0;', admitted_body=original)
    lines += ['}']
    out.write_text('\n'.join(lines)+'\n')


@pytest.fixture(scope='module')
def display_source(tmp_path_factory):
    raw, elf = retail_inputs()
    directory = tmp_path_factory.mktemp('native-display-source')
    extract(Path(raw), Path(elf), directory/'native_display_source_oracle.inc')
    binary = directory/'native-display-source'
    return build_probe(binary, elf, Path(__file__).with_name('native_display_source_cpu.cpp'), timeout=90, compiler='c++')


@pytest.mark.parametrize('case', ['publisher', 'frame', 'restore', 'guards', 'lifetime', 'descriptors'])
def test_source_display_result(display_source, case):
    check_case(display_source, case)


def test_changed_display_author_is_rejected(raw_aot, tmp_path):
    sources = {name: (raw_aot/name).read_bytes() for name in {row[0] for row in DISPLAY_SCOPES}}
    mutations = []
    for name, before, after in (
        ('unit_0001.cpp', b'c.r[15].w[0] + 2048u', b'c.r[15].w[0] + 2049u'),
        ('unit_0020.cpp', b'set32(c.r[15], 640u)', b'set32(c.r[15], 641u)'),
        ('unit_0003.cpp', b'c.r[16].d[0] ^ 3ull', b'c.r[16].d[0] ^ 2ull'),
        ('unit_008F.cpp', b'c.r[5].d[0] & 1ull', b'c.r[5].d[0] & 0ull'),
    ):
        # Restrict the mutation to the authenticated author span, even when
        # another unrelated routine has an identical arithmetic expression.
        first, last = next((a,b) for n,a,b,*_ in DISPLAY_SCOPES if n == name and before in block(sources[n].decode(),a,b).encode())
        source = sources[name].decode()
        body = block(source, first, last)
        changed = source.replace(body, body.replace(before.decode(),after.decode(),1),1).encode()
        assert changed != sources[name]
        mutations.append((name, changed))
    assert_raw_mutations_rejected(tmp_path, mutations, raw=raw_aot)
