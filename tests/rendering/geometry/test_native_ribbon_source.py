"""Compare the live animated ribbon's complete retail and native AOT bodies."""
from pathlib import Path

import pytest

from retail_render_probe import build_probe, check_case, dispatch_body, load_stage, retail_inputs


@pytest.fixture(scope='module')
def ribbon(tmp_path_factory):
    raw, elf = retail_inputs()
    folder=tmp_path_factory.mktemp('native-ribbon')
    residency = load_stage('instrument_texture_residency_units').instrument_unit
    stage = load_stage('instrument_screen_ribbon_units')
    source=(Path(raw)/'unit_007C.cpp').read_text()
    native=stage.instrument_unit('unit_007C.cpp',source,Path(elf).read_bytes())
    native=residency('unit_007C.cpp',native,Path(elf).read_bytes())
    lines=[]
    for kind,text in (('raw',source),('native',native)):
        body=stage.block(text)
        lines += dispatch_body(kind if kind!="native" else "native_aot", body, 'ribbon')
    (folder/'ribbon_oracle.inc').write_text('\n'.join(lines)+'\n')
    binary=folder/'native-ribbon'
    return build_probe(binary, elf, Path(__file__).with_name('native_ribbon_source_cpu.cpp'), timeout=180)


@pytest.mark.parametrize('case',['geometry','resources','suspend','guards'])
def test_native_ribbon_source(ribbon,case):
    check_case(ribbon, case, timeout=60)
