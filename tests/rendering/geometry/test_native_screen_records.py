"""Run the remaining record writers through their actual retail AOT bodies."""
from pathlib import Path

import pytest

from native_compilation_fixture import planned_sources
from aot_stage import source_block
from retail_render_probe import build_probe, check_case, dispatch_body, load_stage, retail_inputs


def extract(raw,elf,out):
    residency = load_stage('instrument_texture_residency_units').instrument_unit
    ranges={'unit_0004.cpp': ((0x1104e8, 0x11074c), (0x111b00, 0x111d2c)),
            'unit_0008.cpp': ((0x123068, 0x1231a8), (0x123408, 0x123550))}
    sources={name:(raw/name).read_text() for name in ranges}
    decoded=planned_sources(raw, elf, ('screen',))
    data=elf.read_bytes()
    native={name:residency(name,decoded[name],data) for name in ranges}
    lines=[]
    for kind,files in (('raw',sources),('native',native)):
        for name,spans in ranges.items():
            body=''.join(source_block(files[name],a,b) for a,b in spans)
            lines += dispatch_body(kind+name[5:9], body, 'screen record')
    out.write_text('\n'.join(lines)+'\n')


@pytest.fixture(scope='module')
def records(tmp_path_factory):
    raw, elf = retail_inputs()
    folder=tmp_path_factory.mktemp('screen-records')
    extract(Path(raw),Path(elf),folder/'screen_records_oracle.inc')
    binary=folder/'screen-records'
    return build_probe(binary, elf, Path(__file__).with_name('native_screen_records_cpu.cpp'))


@pytest.mark.parametrize('case',['geometry','resources','suspend','guards'])
def test_native_screen_records(records,case):
    check_case(records, case)
