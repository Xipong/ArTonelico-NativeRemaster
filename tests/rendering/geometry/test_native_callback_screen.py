"""Exercise display/menu callback leaves from their authenticated raw AOT."""
from pathlib import Path

import pytest

from retail_render_probe import build_probe, check_case, dispatch_body, load_stage, retail_inputs


@pytest.fixture(scope='module')
def callbacks(tmp_path_factory):
    raw, elf = retail_inputs()
    folder=tmp_path_factory.mktemp('callback-screen')
    residency = load_stage('instrument_texture_residency_units').instrument_unit
    stage = load_stage('instrument_screen_callback_units')
    source=(Path(raw)/'unit_0004.cpp').read_text()
    native=stage.instrument_unit('unit_0004.cpp',source,Path(elf).read_bytes())
    native=residency('unit_0004.cpp',native,Path(elf).read_bytes())
    lines=[]
    for kind,text in (('raw',source),('native',native)):
        body=''.join(stage.part(text,a,b) for a,b,*_ in stage.SPANS)
        lines += dispatch_body(kind if kind!="native" else "native_aot", body, 'callback screen')
    (folder/'callback_screen_oracle.inc').write_text('\n'.join(lines)+'\n')
    binary=folder/'callback-screen'
    return build_probe(binary, elf, Path(__file__).with_name('native_callback_screen_cpu.cpp'))


@pytest.mark.parametrize('case',['geometry','resources','suspend','guards'])
def test_native_callback_screen(callbacks,case):
    check_case(callbacks, case)
