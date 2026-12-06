"""Malformed and bounded native source traces fail without another decoder."""
import subprocess
import json
from pathlib import Path
import sys
import pytest

P=Path(__file__).resolve().parents[1]
TOOL = P / 'tools/inspect_art_trace.py'


def write(tmp_path,records):
    path=tmp_path/'trace.jsonl';path.write_text(''.join(json.dumps(row)+'\n' for row in records));return path


def header(**changes):
    return dict(type='header',format='AT1_ART_TRACE02',first=42,last=42,record_limit=4096,**changes)


def inspect(path, output):
    return subprocess.run([sys.executable, str(TOOL), str(path), '--json', str(output)],
                          capture_output=True, text=True, timeout=30)


@pytest.mark.parametrize('closed', [False, True])
def test_inspect_capture_and_read_report(tmp_path, closed):
    rows = [header()]
    if closed:
        rows.append(dict(type='end', records=0, reason='session_end'))
    output = tmp_path / 'report.json'
    result = inspect(write(tmp_path, rows), output)
    assert result.returncode == 0, result.stderr
    report = json.loads(output.read_text())
    assert report['summary']['records'] == 0
    assert report['issues'] == ([] if closed else ['trace has no closing receipt'])
    assert not report['coverage_complete'] and report['pixel_visibility'] == 'not measured'


@pytest.mark.parametrize('tail', [
    '{"type":"packet"}', '{"type":"end","records":1}', '{"type":"end","records":0}\n{"type":"end","records":0}',
    '{"type":"sprite","type":"end","records":0}', '{"type":"end","records":NaN}', '{',
])
def test_invalid_capture_leaves_report_unpublished(tmp_path, tail):
    source = write(tmp_path, [header()])
    with source.open('a') as stream:
        stream.write(tail + '\n')
    output = tmp_path / 'report.json'
    result = inspect(source, output)
    assert result.returncode == 1 and 'inspect_art_trace:' in result.stderr
    assert not output.exists()
