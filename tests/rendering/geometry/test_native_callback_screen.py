"""Exercise display/menu callback leaves from their authenticated raw AOT."""
from pathlib import Path

import pytest

from render_source_probe import (
    compile_probe, instrument_resident_unit, load_stage, oracle_function, retail_inputs, run_case,
)


@pytest.fixture(scope='module')
def callbacks(tmp_path_factory):
    raw, elf = retail_inputs()
    folder=tmp_path_factory.mktemp('callback-screen')
    stage = load_stage('instrument_screen_callback_units')
    unit = 'unit_0004.cpp'
    source = (raw / unit).read_text()
    native = instrument_resident_unit(stage, unit, source, elf.read_bytes())
    lines=[]
    for name, text in (('raw', source), ('native_aot', native)):
        body=''.join(stage.part(text,a,b) for a,b,*_ in stage.SPANS)
        lines.append(oracle_function(name, body))
    (folder/'callback_screen_oracle.inc').write_text('\n'.join(lines)+'\n')
    fixture = Path(__file__).with_name('native_callback_screen_cpu.cpp')
    return compile_probe(fixture, folder), elf


@pytest.mark.parametrize('case',['geometry','resources','suspend','guards'])
def test_native_callback_screen(callbacks,case):
    run_case(callbacks, case)
