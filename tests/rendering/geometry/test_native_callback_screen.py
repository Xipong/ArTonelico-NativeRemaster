"""Exercise display/menu callback leaves from their authenticated raw AOT."""
from pathlib import Path

import pytest

from native_compilation_fixture import planned_sources
from aot_stage import source_block
from retail_render_probe import build_probe, check_case, dispatch_body, load_stage, retail_inputs


@pytest.fixture(scope='module')
def callbacks(tmp_path_factory):
    raw, elf = retail_inputs()
    folder=tmp_path_factory.mktemp('callback-screen')
    residency = load_stage('instrument_texture_residency_units').instrument_unit
    spans=((0x110080,0x1102f4), (0x1115e8,0x1116b8), (0x1116b8,0x111788))
    source=(Path(raw)/'unit_0004.cpp').read_text()
    native=planned_sources(raw, elf, ('screen',))['unit_0004.cpp']
    native=residency('unit_0004.cpp',native,Path(elf).read_bytes())
    lines=[]
    for kind,text in (('raw',source),('native',native)):
        body=''.join(source_block(text,a,b) for a,b in spans)
        lines += dispatch_body(kind if kind!="native" else "native_aot", body, 'callback screen')
    (folder/'callback_screen_oracle.inc').write_text('\n'.join(lines)+'\n')
    binary=folder/'callback-screen'
    return build_probe(binary, elf, Path(__file__).with_name('native_callback_screen_cpu.cpp'))


@pytest.mark.parametrize('case',['geometry','resources','suspend','guards'])
def test_native_callback_screen(callbacks,case):
    check_case(callbacks, case)
