"""Frame statistics preserve spikes and distinguish frame time from throughput."""
import pytest

from benchmark_native_pc_world import battle_pixel_receipts, submission_times
from battle_benchmark_report import batch_rows, frame_rows, summarize, timing_regressions


@pytest.mark.parametrize(('before', 'after', 'fails'), [
    (.5, .76, True),
    (.5, .58, False),
    (.04, .09, False),
    (500, 800, True),
])
def test_large_regression(before, after, fails):
    stats = [{'recording_cpu_ms': summarize([x]*4)} for x in (before, after)]
    assert bool(timing_regressions('scene', *stats, .5)) is fails


def test_battle_timestamps_do_not_include_warmup_or_readback():
    stdout = ('WORLD_FRAME 3 3 0.2 0.1\n'
              'WORLD_FRAME 4 5 0.3 0.2\n'
              'WORLD_FRAME 6 6 0.2 0.1\n'
              'WORLD_FRAME 7 7 0.4 0.3\n'
              'WORLD_BATCH 4 4.0 2.0\n')
    log = ''.join(f'[at1-gpu-queue] submit={t} elapsed_ns={100000*t}\n' for t in range(1, 9))
    assert submission_times(stdout, log, 4, 1) == pytest.approx([.3, .9, .6, .7])
    assert [r['recording_cpu_ms'] for r in frame_rows(stdout, 4, 1)] == [.1, .2, .1, .3]
    assert batch_rows(stdout, 4, 1) == [dict(queue_completed_ms=1, completion_fence_wait_ms=.5)]
    with pytest.raises(ValueError, match='Incomplete World submission timestamps'):
        submission_times(stdout, log.replace('submit=5 ', 'submit=9 '), 4, 1)


def test_battle_pixel_comparison_requires_every_phase():
    rows = [f'WORLD_PIXELS phase={phase} color={phase+1} d32=8 changed=100'
            for phase in (1, 2, 3, 0)]
    expected = battle_pixel_receipts('\n'.join(rows))
    changed = [*rows[:2], rows[2].replace('color=4', 'color=5'), rows[3]]
    assert battle_pixel_receipts('\n'.join(changed)) != expected
    for invalid in (rows[-1:], [rows[0], rows[1], rows[1], rows[3]], rows[::-1]):
        with pytest.raises(ValueError, match='pixel phase receipts'):
            battle_pixel_receipts('\n'.join(invalid))


def test_gpu_work_records_delta_without_dividing_by_zero():
    from benchmark_native_pc_world import GPU_WORK_KEYS, gpu_work_counts, gpu_work_delta
    counts = dict.fromkeys(GPU_WORK_KEYS, 0)
    counts.update(submits=4, passes=8, direct_vertices=120, indirect_vertices=480)
    line = 'BATTLE_GPU_WORK frames=4 ' + ' '.join(f'{k}={v}' for k, v in counts.items())
    before = gpu_work_counts(line, 4)
    after = {**before, 'passes': 4, 'attachment_copy_bytes': 58982400}
    assert before['vertex_inputs'] == 600
    metrics = gpu_work_delta(before, after)
    assert metrics['passes'] == dict(before=8, after=4, delta=-4, percent_change=-50)
    assert metrics['attachment_copy_bytes']['percent_change'] is None
    with pytest.raises(ValueError, match='Incomplete'):
        gpu_work_counts(line.replace('indirect_vertices=480', 'unknown=480'), 4)


def test_summary_uses_individual_samples_and_detects_spikes():
    stats = summarize([1, 1, 1, 13])
    assert stats['p50'] == 1 and stats['p95'] == stats['p99'] == stats['maximum'] == 13
    assert summarize([1, 3])['p50'] == 2
    assert summarize([2, 4], multiplier=4)['total_ms'] == 24
    old = {'vulkan_submission_ms': summarize([1]*24)}
    new = {'vulkan_submission_ms': summarize([1]*23+[13])}
    assert [r['statistic'] for r in timing_regressions('scene', old, new, .5)] == ['maximum']
    # Extra waiting outside execution is caught by throughput, not fence-only timing.
    old = {'completion_wall_ms_per_frame_from_batch': summarize([1]*2),
           'fence_wait_ms_per_frame_from_batch': summarize([.1]*2)}
    new = {'completion_wall_ms_per_frame_from_batch': summarize([2]*2),
           'fence_wait_ms_per_frame_from_batch': summarize([.5]*2)}
    assert [r['metric'] for r in timing_regressions('scene', old, new, .5)] == [
        'completion_wall_ms_per_frame_from_batch']


def test_summary_rejects_missing_frame_receipts():
    from battle_benchmark_report import frame_rows
    stdout = 'WORLD_FRAME 3 3 .54 .42\nWORLD_FRAME 4 4 .44 .38\n'
    assert frame_rows(stdout, 2, 1)[1]['recording_cpu_ms'] == .38
    with pytest.raises(ValueError, match='inconsistent'):
        frame_rows(stdout.replace('WORLD_FRAME 4 4', 'WORLD_FRAME 3 4'), 2, 1)


def test_matched_repeats_keep_a_single_spike_but_only_fail_repeated_spikes():
    from battle_benchmark_report import matched_timing_signals, timing_values

    revisions = ['base', 'head']
    legs = [dict(revision=rev, repeat=repeat, samples=[], vulkan_frames_ms=[],
                 frames=[dict(recording_cpu_ms=x, encode_submit_wall_ms=1) for x in values])
            for rev, repeat, values in [('base', 1, [1]*8), ('head', 1, [1]*7+[4]),
                                         ('base', 2, [1]*8), ('head', 2, [1]*8)]]

    def classify():
        pooled = [{key: summarize(values) for key, values in
                   timing_values([leg for leg in legs if leg['revision'] == rev]).items()}
                  for rev in revisions]
        return matched_timing_signals('arena', legs, revisions, pooled, .5)

    confirmed, isolated = classify()
    assert not confirmed
    assert {row['statistic'] for row in isolated} == {'p95', 'maximum'}
    assert all(row['matching_repeats'] == 1 for row in isolated)
    legs[-1]['frames'][-1]['recording_cpu_ms'] = 4
    confirmed, isolated = classify()
    assert not isolated
    assert {row['statistic'] for row in confirmed} == {'p95', 'maximum'}
    assert all(row['matching_repeats'] == 2 for row in confirmed)
