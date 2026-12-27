import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'tools'))
from gpu_pass_timing import read_passes, select_submissions

P = '[at1-gpu-pass] '


def header():
    return P + 'begin version=1 period_ns=2 valid_bits=8 first=1 last=100'


def row(submit, ordinal, scopes, dropped=0):
    return P + f'submit={submit} list={ordinal} scopes={scopes} dropped={dropped}'


def scope(submit, ordinal, index, kind, pass_id, label, a, b, ns, pipeline=0, phase='source-scene'):
    return P + (f'submit={submit} list={ordinal} scope={index} pass={pass_id} kind={kind} '
                f'phase_hex={phase.encode().hex()} label_hex={label.encode().hex()} pipeline={pipeline} '
                f'begin_tick={a} end_tick={b} elapsed_ns={ns}')


def footer(lists, scopes, dropped=0, skipped_lists=0, skipped_scopes=0, pending=0):
    return P + (f'end lists={lists} scopes={scopes} dropped={dropped} skipped_lists={skipped_lists} '
                f'skipped_scopes={skipped_scopes} pending={pending}')


def fixture():
    return [header(), row(3, 0, 1), scope(3, 0, 0, 'compute', 0, 'source pose α', 250, 4, 20, 7),
            row(4, 0, 1), scope(4, 0, 0, 'transfer', 0, 'upload-buffer', 5, 6, 2, phase='device-upload'),
            row(4, 1, 3), scope(4, 1, 0, 'render_pass', 1, 'world', 10, 90, 160, phase='visual-picture'),
            scope(4, 1, 1, 'graphics', 1, 'qmap', 20, 80, 120, 22, 'visual-picture'),
            scope(4, 1, 2, 'graphics', 1, 'qmap', 50, 80, 60, 22, 'visual-picture'), footer(3, 5)]


def test_exact_submission_and_preceding_source_are_not_combined():
    result = select_submissions(read_passes(fixture()), presents=[4], lookback=2)
    assert result['gpu_capture']['complete']
    exact, source = result['gpu_submissions']
    assert exact['submit'] == 4 and exact['roles'] == ['exact-present']
    assert [x['list'] for x in exact['lists']] == [0, 1]
    assert exact['max_scope_ns'] == 160
    assert exact['pipeline_groups'][0]['nonexclusive_sum_ns'] == 180
    assert source['submit'] == 3 and source['roles'] == ['preceding:4']
    assert source['top_scopes'][0]['label'] == 'source pose α'
    assert source['max_scope_ns'] == 20  # 8-bit wrap and 2 ns/tick


def test_gpu_only_ranks_by_max_scope_not_sum():
    rows = select_submissions(read_passes(fixture()), limit=1)['gpu_submissions']
    assert len(rows) == 1 and rows[0]['submit'] == 4
    assert rows[0]['roles'] == ['ranked-by-max-scope']


def test_missing_query_and_dropped_scope_never_become_zero():
    data = [header(), row(9, 0, 1, 3), scope(9, 0, 0, 'compute', 0, 'skin', '-', '-', '-', 9),
            footer(1, 1, 3, 1, 2)]
    result = select_submissions(read_passes(data), explicit=[9, 10])
    assert not result['gpu_capture']['complete']
    assert result['gpu_capture']['unavailable'] == 1
    assert result['gpu_capture']['skipped_scopes'] == 2
    actual, absent = result['gpu_submissions']
    assert actual['max_scope_ns'] is None and actual['dropped'] == 3
    assert actual['lists'][0]['scopes'][0]['elapsed_ns'] is None
    assert not absent['recorded'] and absent['max_scope_ns'] is None


def test_zero_duration_is_distinct_from_unavailable():
    result = select_submissions(read_passes([header(), row(9, 0, 1),
        scope(9, 0, 0, 'compute', 0, 'skin', 3, 3, 0, 5), footer(1, 1)]))
    assert result['gpu_capture']['complete']
    assert result['gpu_submissions'][0]['max_scope_ns'] == 0


@pytest.mark.parametrize('bad', [
    lambda x: x[:-1],
    lambda x: [*x, *x],
    lambda x: [*x[:2], x[1], *x[2:]],
    lambda x: [*x[:3], x[2], *x[3:]],
    lambda x: [*x[:-1], footer(3, 6)],
    lambda x: [*x[:2], x[2].replace('elapsed_ns=20', 'elapsed_ns=21'+'0'), *x[3:]],
    lambda x: [*x[:2], x[2].replace('begin_tick=250', 'begin_tick=-'), *x[3:]],
    lambda x: [*x[:2], x[2].replace('begin_tick=250', 'begin_tick=256'), *x[3:]],
    lambda x: [*x[:2], x[2].replace('phase_hex=736f757263652d7363656e65', 'phase_hex=ff'), *x[3:]],
])
def test_malformed_or_ambiguous_journal_refused(bad):
    with pytest.raises(ValueError):
        read_passes(bad(fixture()))


def test_stage_invocation_counts_follow_the_exact_pipeline_scope():
    data = fixture()
    line = '[at1-gpu-invocations] submit=4 list=1 scope=2 pass=1 vertex=54 fragment=0 compute=0'
    data.insert(-2, line)
    _, submissions = read_passes(data)
    scopes = submissions[4][1]['scopes']
    assert 'invocations' not in scopes[1]
    assert scopes[2]['invocations'] == {'vertex': 54, 'fragment': 0, 'compute': 0}
    with pytest.raises(ValueError):
        read_passes([*data[:-1], line, data[-1]])
    for malformed in (line.replace('pass=1', 'pass=2'), line.replace('scope=2', 'scope=3')):
        with pytest.raises(ValueError):
            read_passes([*fixture()[:-1], malformed, fixture()[-1]])


def test_local_log_preserves_reports_but_rejects_gaps_inside_the_journal(tmp_path):
    from native_fixture_build import NativeProgram, WARNINGS, run_native

    binary = NativeProgram((Path(__file__).with_name('bounded_log_cpu.cpp'),),
                           includes=('upstream/runtime/host',), flags=WARNINGS).build(tmp_path / 'bounded-log')
    gap = run_native(binary).stdout.strip()
    data = fixture()
    # Missing optional counters would otherwise pass all footer checks.
    with pytest.raises(ValueError, match='full launcher log'):
        read_passes([*data[:-1], gap, data[-1]])
    assert read_passes([gap, *data, gap]) == read_passes(data)
