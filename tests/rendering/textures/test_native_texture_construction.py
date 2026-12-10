"""Run actual eager/deferred TIM constructors and compare their owned images."""
from pathlib import Path

import pytest

from native_compilation_fixture import planned_sources
from aot_stage import source_block as block
from aot_slices import entry_pc_function
from retail_render_probe import build_probe, check_case, retail_inputs, texture_pc_function


def extract(raw,elf,out):
    spans=((0x109a8c,0x109c24),(0x109c24,0x109d88),(0x109d88,0x109e94),
           (0x109e94,0x109f70),(0x10a064,0x10a234),(0x10a234,0x10a3a8),(0x10ae48,0x10b178))
    sources={name:(raw/name).read_text() for name in ('unit_0002.cpp','unit_008F.cpp')}
    native=planned_sources(raw, elf, ('screen',))
    bodies={kind: ''.join(block(files['unit_0002.cpp'],a,b) for a,b in spans)
            for kind, files in (('raw',sources),('native',native))}
    for name,lo,hi in (('reorder',0x109798,0x1098a4),('convert16',0x10998c,0x109a8c),
                       ('dimensions',0x109f70,0x10a064),('repack32',0x1098a4,0x10998c),
                       ('expand16',0x10ab24,0x10abd8),('luminance',0x10ad84,0x10ae48),
                       ('palette_copy',0x10b178,0x10b1e8)):
        bodies[name]=block(sources['unit_0002.cpp'],lo,hi)
    bodies['setup']=block(sources['unit_008F.cpp'],0x33e018,0x33e200)
    bodies['retired']=block(native['unit_0003.cpp'],0x10ca18,0x10caa8)
    lines=[]
    for name, body in bodies.items():
        lines += texture_pc_function(name, body, 'throw std::runtime_error("unexpected texture constructor entry");')
    lines += entry_pc_function('source_pc', sources['unit_0002.cpp'],
                               'throw std::runtime_error("unexpected source texture call");')
    out.write_text('\n'.join(lines)+'\n')


@pytest.fixture(scope='module')
def construction(tmp_path_factory):
    raw, elf = retail_inputs()
    folder=tmp_path_factory.mktemp('texture-construction')
    extract(Path(raw),Path(elf),folder/'texture_construction_oracle.inc')
    binary=folder/'texture-construction'
    return build_probe(binary, elf, Path(__file__).with_name('native_texture_construction_cpu.cpp'))


@pytest.mark.parametrize('case',['images','palettes','conversion','suspend','readiness','guards'])
def test_native_texture_construction(construction,case):
    check_case(construction, case)
