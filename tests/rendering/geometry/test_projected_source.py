"""Execute every remaining retail projected author before and after cutover."""
from pathlib import Path

import pytest
from native_compilation_fixture import planned_sources

from aot_slices import entry_pc_function, pc_function
from retail_render_probe import build_probe, check_case, load_stage, retail_inputs


def extract(raw,elf,out):
    module=load_stage('instrument_projected_units');data=elf.read_bytes()
    sources={name:(raw/name).read_text() for name in module.SPANS}
    planned=planned_sources(raw,elf,('texture_readiness',))
    native={name:module.instrument_unit(name,planned[name],data) for name in sources}
    parts={}
    for kind,files in (('raw',sources),('native',native)):
        for name,spans in module.SPANS.items():
            parts[kind+name[5:9]]=''.join(module.block(files[name],a,b) for a,b,*_ in spans)
    parts['projector']=module.block(sources['unit_0016.cpp'],0x15873c,0x15884c)
    parts['native_projector']=module.block(native['unit_0016.cpp'],0x15873c,0x15884c)
    lines=['namespace proof {']
    for name in ('unit_0001','unit_0003','unit_0015','unit_0016'):
        lines += [f'void {name}(ps2::Cpu&,unsigned,unsigned);']
    lines+=['}','namespace oracle {using namespace ps2;using namespace proof;']
    for name, body in parts.items():
        lines += pc_function(name, body, 'throw std::runtime_error("unexpected projected source entry");')
    lines += ['}', 'namespace proof {']
    for name, text in sources.items():
        lines += entry_pc_function('pc_' + name[5:9], text,
                                   'throw std::runtime_error("unexpected source unit entry");')
    lines += ['}']
    out.write_text('\n'.join(lines)+'\n')


@pytest.fixture(scope='module')
def projected(tmp_path_factory):
    raw, elf = retail_inputs()
    folder=tmp_path_factory.mktemp('projected-source')
    extract(Path(raw),Path(elf),folder/'projected_source_oracle.inc')
    binary=folder/'projected'
    return build_probe(binary, elf, Path(__file__).with_name('projected_source_cpu.cpp'))


@pytest.mark.parametrize('case',['shapes','resources','suspend','stq','guards','math','camera'])
def test_projected_source(projected,case):
    check_case(projected, case)
