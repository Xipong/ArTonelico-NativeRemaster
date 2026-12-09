"""Compare the actual projected record leaves with their native publications."""
from pathlib import Path

import pytest

from retail_render_probe import build_probe, check_case, dispatch_body, load_stage, retail_inputs


def extract(raw,elf,out):
    residency = load_stage('instrument_texture_residency_units').instrument_unit
    owner=load_stage('instrument_geometry_record_units');data=elf.read_bytes()
    sources={name:(raw/name).read_text() for name in owner.SPANS}
    native={name:owner.instrument_unit(name,text,data) for name,text in sources.items()}
    native={name:residency(name,text,data) for name,text in native.items()}
    lines=[]
    for kind,files in (('raw',sources),('native',native)):
        for name,spans in owner.SPANS.items():
            body=''.join(owner.block(files[name],a,b) for a,b,*_ in spans if kind=='native' or a!=0x136aa0)
            lines += dispatch_body(kind+name[5:9], body, 'geometry record')
    out.write_text('\n'.join(lines)+'\n')


@pytest.fixture(scope='module')
def records(tmp_path_factory):
    raw, elf = retail_inputs()
    folder=tmp_path_factory.mktemp('geometry-records')
    extract(Path(raw),Path(elf),folder/'geometry_records_oracle.inc')
    binary=folder/'geometry-records'
    return build_probe(binary, elf, Path(__file__).with_name('native_geometry_records_cpu.cpp'))


@pytest.mark.parametrize('case',['geometry','resources','suspend','material','guards'])
def test_native_geometry_records(records,case):
    check_case(records, case)
