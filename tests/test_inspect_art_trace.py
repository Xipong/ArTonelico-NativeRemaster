"""Malformed and bounded native source traces fail without another decoder."""
import importlib.util
import json
from pathlib import Path
import sys
import pytest

P=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(P/'tools'))
import inspect_art_trace as trace


def write(tmp_path,records):
    path=tmp_path/'trace.jsonl';path.write_text(''.join(json.dumps(row)+'\n' for row in records));return path


def header(**changes):
    return dict(type='header',format='AT1_ART_TRACE02',first=42,last=42,record_limit=4096,**changes)


def test_empty_and_closed_trace(tmp_path):
    report=trace.analyze(write(tmp_path,[header(),dict(type='end',records=0,reason='session_end')]))
    assert report['summary']['records']==0 and not report['issues']
    assert not report['coverage_complete'] and report['pixel_visibility']=='not measured'
    assert trace.analyze(write(tmp_path,[header()]))['issues']==['trace has no closing receipt']


@pytest.mark.parametrize('records',[
    [],[dict(type='header',format='AT1_ART_TRACE01')],
    [dict(type='header',format='AT1_ART_TRACE02',first=43,last=42,record_limit=4096)],
    [header(),dict(type='packet')],
    [header(),dict(type='end',records=1)],
    [header(),dict(type='end',records=0),dict(type='end',records=0)],
])
def test_invalid_trace(tmp_path,records):
    with pytest.raises(ValueError):trace.analyze(write(tmp_path,records))


def test_duplicate_fields_and_limits(tmp_path):
    with pytest.raises(ValueError):trace.decode('{"type":"sprite","type":"end"}')
    with pytest.raises(ValueError):trace.decode('{"value":NaN}')
    with pytest.raises(ValueError):trace.Limits(max_rows=4097)
    with pytest.raises(ValueError):trace.analyze(write(tmp_path,[header()]),trace.Limits(max_bytes=8))
    with pytest.raises(ValueError):trace.analyze(write(tmp_path,[header()]),trace.Limits(max_line_bytes=8))
