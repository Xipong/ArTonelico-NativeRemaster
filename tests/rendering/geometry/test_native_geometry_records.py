"""Compare the actual projected record leaves with their native publications."""
from pathlib import Path

import pytest

from render_source_probe import (
    compile_probe, instrument_resident_unit, load_stage, oracle_function, retail_inputs, run_case,
)


def extract(raw,elf,out):
    owner = load_stage('instrument_geometry_record_units')
    data = elf.read_bytes()
    sources={name:(raw/name).read_text() for name in owner.SPANS}
    native = {name: instrument_resident_unit(owner, name, text, data) for name, text in sources.items()}
    lines=[]
    for kind,files in (('raw',sources),('native',native)):
        for name,spans in owner.SPANS.items():
            body=''.join(owner.block(files[name],a,b) for a,b,*_ in spans if kind=='native' or a!=0x136aa0)
            lines.append(oracle_function(kind + name[5:9], body))
    out.write_text('\n'.join(lines)+'\n')


@pytest.fixture(scope='module')
def records(tmp_path_factory):
    raw, elf = retail_inputs()
    folder=tmp_path_factory.mktemp('geometry-records')
    extract(raw,elf,folder/'geometry_records_oracle.inc')
    fixture = Path(__file__).with_name('native_geometry_records_cpu.cpp')
    return compile_probe(fixture, folder), elf


@pytest.mark.parametrize('case',['geometry','resources','suspend','material','guards'])
def test_native_geometry_records(records,case):
    run_case(records, case)
