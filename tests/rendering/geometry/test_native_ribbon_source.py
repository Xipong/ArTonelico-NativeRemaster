"""Compare the live animated ribbon's complete retail and native AOT bodies."""
from pathlib import Path

import pytest

from render_source_probe import (
    compile_probe, instrument_resident_unit, load_stage, oracle_function, retail_inputs, run_case,
)


@pytest.fixture(scope='module')
def ribbon(tmp_path_factory):
    raw, elf = retail_inputs()
    folder=tmp_path_factory.mktemp('native-ribbon')
    stage = load_stage('instrument_screen_ribbon_units')
    unit = 'unit_007C.cpp'
    source = (raw / unit).read_text()
    native = instrument_resident_unit(stage, unit, source, elf.read_bytes())
    lines=[]
    for name, text in (('raw', source), ('native_aot', native)):
        body=stage.block(text)
        lines.append(oracle_function(name, body))
    (folder/'ribbon_oracle.inc').write_text('\n'.join(lines)+'\n')
    fixture = Path(__file__).with_name('native_ribbon_source_cpu.cpp')
    return compile_probe(fixture, folder, timeout=180), elf


@pytest.mark.parametrize('case',['geometry','resources','suspend','guards'])
def test_native_ribbon_source(ribbon,case):
    run_case(ribbon, case, timeout=60)
