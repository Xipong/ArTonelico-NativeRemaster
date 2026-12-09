"""Run the remaining record writers through their actual retail AOT bodies."""
from pathlib import Path

import pytest

from render_source_probe import (
    compile_probe, instrument_resident_unit, load_stage, oracle_function, retail_inputs, run_case,
)


def extract(raw,elf,out):
    module = load_stage('instrument_screen_record_units')
    data = elf.read_bytes()
    sources={name:(raw/name).read_text() for name in module.SPANS}
    native = {name: instrument_resident_unit(module, name, text, data) for name, text in sources.items()}
    lines=[]
    for kind,files in (('raw',sources),('native',native)):
        for name,spans in module.SPANS.items():
            body=''.join(module.block(files[name],a,b) for a,b,*_ in spans)
            lines.append(oracle_function(kind + name[5:9], body))
    out.write_text('\n'.join(lines)+'\n')


@pytest.fixture(scope='module')
def records(tmp_path_factory):
    raw, elf = retail_inputs()
    folder=tmp_path_factory.mktemp('screen-records')
    extract(raw,elf,folder/'screen_records_oracle.inc')
    fixture = Path(__file__).with_name('native_screen_records_cpu.cpp')
    return compile_probe(fixture, folder), elf


@pytest.mark.parametrize('case',['geometry','resources','suspend','guards'])
def test_native_screen_records(records,case):
    run_case(records, case)
