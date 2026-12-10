"""Retail boot/material authors and final native display call sites, without transport."""
from pathlib import Path
import re

import pytest

from aot_slices import entry_pc_function, pc_function
from native_compilation_fixture import planned_sources
from aot_stage import source_block as block
from retail_render_probe import build_probe, check_case, retail_inputs


RETIRED = {
    'unit_008B.cpp': ((0x32eb28, 0x32ec00), (0x32f710, 0x32fae0),),
    'unit_008C.cpp': ((0x330100, 0x330bc8), (0x330e78, 0x331200), (0x331300, 0x3313c8),),
    'unit_008D.cpp': ((0x3351a8, 0x3352c0), (0x335520, 0x335628), (0x335628, 0x335758), (0x335758, 0x335810), (0x335c00, 0x335c50), (0x335c98, 0x335d08), (0x335d08, 0x335e30), (0x335e30, 0x335e78),),
    'unit_008F.cpp': ((0x33d2a8, 0x33d6e0), (0x33d9d0, 0x33dc68), (0x33ec78, 0x33ef60), (0x33f088, 0x33f170), (0x33e200, 0x33e340), (0x33e4c0, 0x33eb50),),
}


def extract(raw, elf, out):
    transformed = planned_sources(raw, elf, ('resource', 'screen'), output=out.parent)
    sources = {name: (raw / name).read_text() for name in (*RETIRED, 'unit_0001.cpp', 'unit_0002.cpp')}
    sdk = sources['unit_008F.cpp']
    material = sources['unit_008D.cpp']
    parts = {
        'main': block(transformed['unit_0001.cpp'], 0x106320, 0x10694c),
        'publish': block(transformed['unit_008F.cpp'], 0x33ef60, 0x33efc0),
        'crt': block(sdk, 0x33cff0, 0x33d190),
        'allocation': block(transformed['unit_0000.cpp'], 0x10063c, 0x100940),
        'release': block(transformed['unit_0014.cpp'], 0x1509d0, 0x150a08),
        'descriptors': block(transformed['unit_0003.cpp'], 0x10d1ec, 0x10d3b4),
        'dimensions': block(sources['unit_0002.cpp'], 0x109f70, 0x10a064),
        'defaults': block(sources['unit_0001.cpp'], 0x10642c, 0x1064f0)+'    return;\n',
        'setters': ''.join(block(material,a,b) for a,b,*_ in RETIRED['unit_008D.cpp']),
    }
    # Actual final-stage labels retain no transport work, including a direct
    # entry into an old continuation. Execute those entries in the guard case.
    for unit in ('008B','008C','008D','008F'):
        name=f'unit_{unit}.cpp'
        parts['retired_'+unit] = ''.join(block(transformed[name],a,b) for a,b,*_ in RETIRED[name])
    callees = sorted(set(re.findall(r'\b(unit_[0-9A-F]{4})\(c,', ''.join(parts.values()))))
    lines = ['#include "at1_graphics_boot_bindings.hpp"', '#include "at1_display_bindings.hpp"', 'namespace proof {']
    lines += [f'void {name}(ps2::Cpu&,unsigned,unsigned);' for name in callees]
    lines += ['}', 'namespace oracle { using namespace ps2;using namespace proof;']
    for name, body in parts.items():
        lines += pc_function(name, body, 'throw std::runtime_error("unexpected boot oracle entry");')
    lines += ['}', 'namespace proof {']
    for unit in ('008D', '008F'):
        lines += entry_pc_function('pc_' + unit, sources[f'unit_{unit}.cpp'],
                                   'throw std::runtime_error("unexpected source unit entry");')
    lines += ['}']
    out.write_text('\n'.join(lines)+'\n')


@pytest.fixture(scope='module')
def graphics_boot(tmp_path_factory):
    raw, elf = retail_inputs()
    directory=tmp_path_factory.mktemp('graphics-boot')
    extract(Path(raw),Path(elf),directory/'native_graphics_boot_oracle.inc')
    binary=directory/'graphics-boot'
    return build_probe(binary, elf, Path(__file__).with_name('native_graphics_boot_cpu.cpp'), timeout=90)


@pytest.mark.parametrize('case',['boot','frame','material','guards'])
def test_native_graphics_boot(graphics_boot,case):
    check_case(graphics_boot, case)
