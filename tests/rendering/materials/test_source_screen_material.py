"""Execute the retail material/line authors and their native replacement."""
import os
from pathlib import Path
import re

import pytest

from aot_slices import entry_pc_function, pc_function
from native_compilation_fixture import assert_raw_mutations_rejected, planned_sources
from aot_stage import source_block
from native_screen_plan import MATERIALS
from retail_render_probe import build_probe, check_case, load_stage, retail_inputs


def extract(raw, elf, out):
    original = (raw/'unit_0003.cpp').read_text()
    native = planned_sources(raw, elf, ('screen',), output=out.parent)['unit_0003.cpp']
    spans = [(first, last) for first, last, name in MATERIALS if name is not None]
    wrappers = [(0x10e3b4, 0x10e490), (0x10ec9c, 0x10ed5c)]
    before = '\n'.join(source_block(original, first, last) for first, last in spans+wrappers)
    after = '\n'.join(source_block(native, first, last) for first, last, *_ in MATERIALS)
    after += '\n'+'\n'.join(source_block(native, first, last) for first, last in wrappers)
    callees = sorted(set(re.findall(r'\b(unit_[0-9A-F]{4})\(c,', before)))
    lines = ['#include "at1_screen_material_bindings.hpp"', 'namespace proof {']
    lines += [f'void {name}(ps2::Cpu&,unsigned,unsigned);' for name in callees]
    lines += ['}', 'namespace oracle {using namespace ps2;using namespace proof;']
    for name, body in [('original', before), ('native', after)]:
        lines += pc_function(name, body, 'throw std::runtime_error("unexpected material source entry");')
    lines += ['}', 'namespace proof {']
    lines += entry_pc_function('source_pc', original,
                               'throw std::runtime_error("unexpected material source callee");',
                               admitted_body=before)
    lines += ['}']
    out.write_text('\n'.join(lines)+'\n')


@pytest.fixture(scope='module')
def material_source(tmp_path_factory):
    raw, elf = retail_inputs()
    directory = tmp_path_factory.mktemp('native-screen-material')
    extract(Path(raw), Path(elf), directory/'source_screen_material_oracle.inc')
    binary = directory/'source-screen-material'
    return build_probe(binary, elf, Path(__file__).with_name('source_screen_material_cpu.cpp'), timeout=90, compiler='c++')


@pytest.mark.parametrize('case', ['materials', 'line', 'order', 'guards', 'wrappers'])
def test_source_screen_material(material_source, case):
    check_case(material_source, case)


def test_reject_changed_material_author(raw_aot, tmp_path):
    raw = (raw_aot/'unit_0003.cpp').read_text()
    data = Path(os.environ['AT1_ELF']).read_bytes()
    part = source_block(raw, 0x10e490, 0x10e5ec)
    changed = raw.replace(part, part.replace('<< 14;', '<< 15;', 1), 1)
    assert changed != raw
    native = planned_sources(raw_aot, Path(os.environ['AT1_ELF']), ('screen',))['unit_0003.cpp']
    assert_raw_mutations_rejected(tmp_path, [('unit_0003.cpp', changed.encode()), ('unit_0003.cpp', native.encode())],
                                  raw=raw_aot)
