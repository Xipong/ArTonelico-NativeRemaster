"""A timing gate must reject a repeated large regression, not a noisy leg."""
import pytest

from benchmark_native_pc_world import regression_legs, submission_times


@pytest.mark.parametrize(('after', 'fails'), [
    ([.76, .9], True),  # positive control: excess time on both matched runs
    ([.76, .58], False),  # one noisy run isn't sufficient
    ([.61, .61], False),  # relative threshold alone isn't sufficient
])
def test_paired_battle_gate(after, fails):
    assert regression_legs([.5, .5], after, ratio=1.2, floor_ms=.15) is fails


def test_battle_timestamps_do_not_include_warmup_or_readback():
    stdout = 'WORLD_RANGE 3 6\n'
    log = ''.join(f'[at1-gpu-queue] submit={t} elapsed_ns={100000*t}\n' for t in range(1, 8))
    assert submission_times(stdout, log, 4) == [.45]
    with pytest.raises(ValueError, match='Incomplete World submission timestamps'):
        submission_times(stdout, log.replace('submit=5', 'submit=8'), 4)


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


def test_summary_uses_individual_submissions_and_pooled_quantiles():
    from battle_benchmark_report import summarize
    stdout = 'WORLD_RANGE 3 6\n'
    log = ''.join(f'[at1-gpu-queue] submit={t} elapsed_ns={100000*t}\n' for t in range(1, 8))
    assert submission_times(stdout, log, 4, per_frame=True) == [.3, .4, .5, .6]
    assert summarize([1, 1, 1]+[9])['p50'] == 1
    assert summarize([2, 4], multiplier=4)['total_ms'] == 24


def test_summary_rejects_missing_frame_receipts():
    from battle_benchmark_report import frame_rows
    stdout = 'WORLD_RANGE 3 4\nWORLD_FRAME 3 .54 .42\nWORLD_FRAME 4 .44 .38\n'
    assert frame_rows(stdout, 2, 1)[1]['recording_cpu_ms'] == .38
    with pytest.raises(ValueError, match='inconsistent'):
        frame_rows(stdout.replace('WORLD_FRAME 4', 'WORLD_FRAME 3'), 2, 1)
