"""Compare the live animated ribbon's complete retail and native AOT bodies."""
from pathlib import Path

import pytest
from native_compilation_fixture import planned_sources

from retail_render_probe import build_probe, check_case, dispatch_body, load_stage, retail_inputs


@pytest.fixture(scope='module')
def ribbon(tmp_path_factory):
    raw, elf = retail_inputs()
    folder=tmp_path_factory.mktemp('native-ribbon')
    stage = load_stage('instrument_screen_ribbon_units')
    source=(Path(raw)/'unit_007C.cpp').read_text()
    planned=planned_sources(raw,elf,('texture_readiness',))
    native=stage.instrument_unit('unit_007C.cpp',planned['unit_007C.cpp'],Path(elf).read_bytes())
    assert 'vu::' not in stage.block(native) and 'c.vu0' not in stage.block(native)
    lines=[]
    for kind,text in (('raw',source),('native',native)):
        body=stage.source_block(text,*stage.LIFETIME)+stage.block(text)
        lines += dispatch_body(kind if kind!="native" else "native_aot", body, 'ribbon')
    helper=(Path(raw)/'unit_0090.cpp').read_text()
    lines += dispatch_body('identity_helper',stage.source_block(helper,0x341f68,0x341f90),'ribbon identity')
    leaf=(Path(raw)/'unit_0004.cpp').read_text()
    screen=planned_sources(raw,elf,('screen',))
    for name,text in (('raw_cap',leaf),('native_cap',screen['unit_0004.cpp'])):
        lines += dispatch_body(name,stage.source_block(text,0x111b00,0x111d2c),'ribbon cap')
    (folder/'ribbon_oracle.inc').write_text('\n'.join(lines)+'\n')
    binary=folder/'native-ribbon'
    return build_probe(binary, elf, Path(__file__).with_name('native_ribbon_source_cpu.cpp'), timeout=180)


@pytest.mark.parametrize('case',['geometry','resources','suspend','guards','temporal','lifetime','caps','camera-cache'])
def test_native_ribbon_source(ribbon,case):
    check_case(ribbon, case, timeout=60)
