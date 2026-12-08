import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'tools/retail_workload'))
from llvmpipe_costs import group_spans, llvm_intersection, read_calls, validate_clock


def scope(kind, begin, end, label='world', pipeline=0):
    return dict(phase='visual-picture', pass_id=1, kind=kind, begin_tick=begin,
                end_tick=end, label=label, pipeline=pipeline)


def test_end_rendering_interval_retains_only_a_proven_single_pipeline():
    envelope = scope('render_pass', 10, 100)
    a, b = scope('graphics', 20, 40, 'shader', 77), scope('graphics', 35, 60, 'shader', 77)
    rows = [dict(dropped=0, scopes=[envelope, a, b])]
    assert group_spans(rows)[('visual-picture', 'pass residual', 'world / shader', 77)] == [(10, 20), (60, 100)]
    for incomplete in (dict(dropped=1, scopes=[envelope, a]), dict(dropped=0, scopes=[envelope, a, dict(b, pipeline=78)]),
                       dict(dropped=0, scopes=[envelope, a, dict(b, begin_tick=None, end_tick=None)])):
        assert ('visual-picture', 'pass residual', 'world / unresolved', None) in group_spans([incomplete])


def test_parallel_jit_uses_wall_union_and_no_fractional_thread_cpu_estimate():
    costs = llvm_intersection([(5, 25)], [(0, 15, 12, 'get_pointer', 'partial'),
                                         (10, 20, 9, 'get_pointer', 'full'),
                                         (12, 17, 3, 'run_passes', 'full')])
    assert costs['llvm_wall_overlap_ns'] == 15
    assert costs['partial_llvm_calls'] == 1
    assert [r['cpu_ns'] for r in costs['fully_contained_llvm_cpu_ns']] == [9, 3]


def test_corrupt_or_nested_cpu_intervals_are_rejected(tmp_path):
    path = tmp_path / 'jit.tsv'
    path.write_text('count=2 limit=5\nbegin_ns\tend_ns\tcpu_ns\ttid\toperation\tvalue\n'
                    '1\t5\t4\t1\tget_pointer\tx\n2\t4\t2\t1\trun_passes\tx\n')
    with pytest.raises(ValueError, match='overlapping'):
        read_calls(path)
    path.write_text(path.read_text().replace('count=2', 'count=3'))
    with pytest.raises(ValueError, match='incomplete'):
        read_calls(path)


def test_clock_requires_measured_monotonic_device_domain(tmp_path):
    path = tmp_path / 'clock'
    path.write_text('name=llvmpipe (LLVM 19.1.7) period=1.000000\n'
                    'gpu=102 monotonic=103 delta_ns=0 max_deviation_ns=1\n'
                    'gpu=112 monotonic=112 delta_ns=0 max_deviation_ns=1\n')
    with pytest.raises(ValueError, match='calibrate'):
        validate_clock(path)
