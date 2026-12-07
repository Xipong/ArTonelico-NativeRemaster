"""One report for CPU, Vulkan, completed batches and actual renderer work."""
import math
from collections import Counter
from statistics import median


def frame_rows(output, batch, sample_batches):
    rows = []
    for line in output.splitlines():
        if not line.startswith('WORLD_FRAME '):
            continue
        _, first, last, wall, cpu = line.split()
        first, last = int(first), int(last)
        wall, cpu = float(wall), float(cpu)
        if (first < 1 or last < first or (rows and first != rows[-1]['last_submit']+1)
                or not math.isfinite(wall) or wall <= 0 or not math.isfinite(cpu) or cpu < 0):
            raise ValueError('Missing or inconsistent per-frame CPU receipt')
        rows.append(dict(first_submit=first, last_submit=last,
                         encode_submit_wall_ms=wall, recording_cpu_ms=cpu))
    if len(rows) != batch*sample_batches:
        raise ValueError('Missing or inconsistent per-frame CPU receipt')
    return rows


def batch_rows(output, batch, sample_batches):
    rows = []
    for line in output.splitlines():
        if not line.startswith('WORLD_BATCH '):
            continue
        _, count, elapsed, wait = line.split()
        elapsed, wait = float(elapsed), float(wait)
        if (int(count) != batch or not math.isfinite(elapsed) or not math.isfinite(wait)
                or not 0 <= wait <= elapsed or elapsed <= 0):
            raise ValueError('Malformed World batch timing')
        rows.append(dict(queue_completed_ms=elapsed/batch, completion_fence_wait_ms=wait/batch))
    if len(rows) != sample_batches:
        raise ValueError('Missing World batch timing samples')
    return rows


def timing_values(legs):
    batches = [sample for leg in legs for sample in leg['samples']]
    frames = [frame for leg in legs for frame in leg['frames']]
    values = {
        'recording_cpu_ms': [f['recording_cpu_ms'] for f in frames],
        'encode_submit_wall_ms': [f['encode_submit_wall_ms'] for f in frames],
        'vulkan_submission_ms': [t for leg in legs for t in leg['vulkan_frames_ms']],
        'completion_wall_ms_per_frame_from_batch': [b['queue_completed_ms'] for b in batches],
        'fence_wait_ms_per_frame_from_batch': [b['completion_fence_wait_ms'] for b in batches],
    }
    return {key: series for key, series in values.items() if series}


def summarize(values, multiplier=1):
    if not values or any(not math.isfinite(v) or v < 0 for v in values):
        raise ValueError('Empty or invalid timing series')
    sorted_values = sorted(values)
    return dict(samples=len(values), total_ms=math.fsum(values)*multiplier,
                mean=math.fsum(values)/len(values), p50=median(sorted_values),
                p95=sorted_values[math.ceil(.95*len(values))-1],
                p99=sorted_values[math.ceil(.99*len(values))-1], maximum=sorted_values[-1])


def timing_regressions(scene, before, after, fraction):
    """One coarse threshold for actual frame timings and batch throughput."""
    regressions = []
    for metric, old in before.items():
        new = after[metric]
        # Residual fence wait alone can grow when CPU and device overlap changes.
        keys = ('p50',) if metric == 'completion_wall_ms_per_frame_from_batch' else (
            () if metric.endswith('_from_batch') else ('p50', 'p95', 'maximum'))
        for key in keys:
            a, b = old[key], new[key]
            if a > 0 and b >= a*(1+fraction) and b-a >= .1:
                regressions.append(dict(scene=scene, metric=metric, statistic=key,
                                        before_ms=a, after_ms=b, percent_change=(b/a-1)*100))
    return regressions


def matched_timing_signals(scene, legs, revisions, pooled, fraction):
    """Report one-off timing spikes without treating them as confirmed regressions."""
    hits = Counter()
    for repeat in sorted({leg['repeat'] for leg in legs}):
        pair = [[leg for leg in legs if leg['repeat'] == repeat and leg['revision'] == rev]
                for rev in revisions]
        if any(len(side) != 1 for side in pair):
            raise ValueError('Timing warning requires matched repeats')
        stats = [{key: summarize(values) for key, values in timing_values(side).items()}
                 for side in pair]
        hits.update((row['metric'], row['statistic'])
                    for row in timing_regressions(scene, *stats, fraction))
    confirmed, unconfirmed = [], []
    for row in timing_regressions(scene, *pooled, fraction):
        count = hits[row['metric'], row['statistic']]
        (confirmed if count >= 2 else unconfirmed).append(dict(row, matching_repeats=count))
    return confirmed, unconfirmed


def summarize_report(report):
    """Pool observations rather than averaging scene percentiles."""
    revisions = report['revisions']
    rows = []
    for scene in (*report['scenes'], 'all'):
        sides = []
        for revision in revisions:
            legs = [leg for leg in report['measurements'] if leg['revision'] == revision and
                    (scene == 'all' or leg['scene'] == scene)]
            work = [row for row in report['gpu_work'] if row['revision'] == revision and
                    (scene == 'all' or row['scene'] == scene)]
            counts = Counter()
            for row in work:
                counts.update(row['counts'])
            stages = Counter()
            for entry in report['stages']:
                if entry['revision'] == revision and (scene == 'all' or entry['scene'] == scene):
                    stages[entry['stage']] += entry['wall_s']
            series = timing_values(legs)
            stats = {key: summarize(values, report['iterations_per_batch'] if key.endswith('_from_batch') else 1)
                     for key, values in series.items()}
            sides.append(dict(revision=revision, time=stats, run_wall_s=dict(stages), gpu_work=dict(counts),
                              measured_frames=len(series['recording_cpu_ms']),
                              counted_frames=len(work)*report['counted_frames']))
        if (sides[0]['measured_frames'] != sides[1]['measured_frames'] or
            sides[0]['counted_frames'] != sides[1]['counted_frames']):
            raise ValueError('Battle summary requires the same frame counts in both revisions')
        rows.append(dict(scene=scene, baseline=sides[0], candidate=sides[1]))
    return rows


def summary_markdown(report):
    both = report['battle_summary'][-1]
    a, b = both['baseline'], both['candidate']
    text = [
        '# Battle effects benchmark',
        '',
        f"Adapter: {report['measurements'][0]['adapter'].removeprefix('[gpu] Vulkan: ')}",
        f"Full test wall time: {report['test_wall_s']:.1f} s, including building both versions.",
        f"Matched RGBA/D32 across four phases in each of {len(report['scenes'])} scenes.",
        f"Per revision: {a['measured_frames']} timed frames per timing pass; "
        f"{a['counted_frames']} separately counted frames.",
        '',
        f"| Metric | Baseline {a['revision'][:8]} | Candidate {b['revision'][:8]} | Change |",
        '|---|---:|---:|---:|',
    ]
    def compare(label, left, right, digits=2):
        delta = (f'{(right-left)*100/left:+.1f}%' if left else
                 f'{right-left:+.{digits}f}' if right else 'unchanged')
        text.append(f'| {label} | {left:.{digits}f} | {right:.{digits}f} | {delta} |')
    for key in ('build', 'pixel_and_work', 'host_timing', 'vulkan_timing'):
        compare(f'{key.replace("_", " ")} wall (s)', a['run_wall_s'][key], b['run_wall_s'][key])
    labels = {
        'recording_cpu_ms': 'Recording-thread CPU',
        'encode_submit_wall_ms': 'Encode/submit wall',
        'vulkan_submission_ms': 'Device execution per frame (Vulkan timestamps)',
        'completion_wall_ms_per_frame_from_batch': 'Batch completion / frames',
        'fence_wait_ms_per_frame_from_batch': 'Batch fence wait / frames',
    }
    for key, label in labels.items():
        compare(f'{label} total (ms)', a['time'][key]['total_ms'], b['time'][key]['total_ms'])
        for q in ('p50', 'p95', 'p99', 'maximum'):
            compare(f'{label} {q} (ms)', a['time'][key][q], b['time'][key][q], 3)
    for key in a['gpu_work']:
        compare(key.replace('_', ' '), a['gpu_work'][key], b['gpu_work'][key], 0)
    for scene in report['battle_summary'][:-1]:
        left, right = scene['baseline'], scene['candidate']
        text += ['', f"## {scene['scene']}", '',
                 '| Metric | Baseline | Candidate | Change |',
                 '|---|---:|---:|---:|']
        for key, label in labels.items():
            for q in ('p50', 'p95', 'p99', 'maximum'):
                compare(f'{label} {q} (ms)', left['time'][key][q], right['time'][key][q], 3)
        for key in left['gpu_work']:
            compare(key.replace('_', ' '), left['gpu_work'][key], right['gpu_work'][key], 0)
    if report['regressions']:
        text += ['', '## Large timing regressions', '']
        for row in report['regressions']:
            text.append(f"- {row['scene']} / {row['metric']} {row['statistic']}: "
                        f"{row['before_ms']:.3f} → {row['after_ms']:.3f} ms "
                        f"({row['percent_change']:+.1f}%)")
    if report.get('unconfirmed_timing_signals'):
        text += ['', '## Unconfirmed timing spikes (do not fail)', '']
        for row in report['unconfirmed_timing_signals']:
            text.append(f"- {row['scene']} / {row['metric']} {row['statistic']}: "
                        f"{row['before_ms']:.3f} → {row['after_ms']:.3f} ms "
                        f"({row['matching_repeats']} matched repeats)")
    text += ['', 'CPU and Vulkan are separate runs and cannot be added into one frame time.',
             'The fence and completion percentiles are over batch averages, not individual frames.',
             'GPU counters are command/work quantities, not instructions or VRAM traffic.',
             'If this is software Vulkan, its queue times are CPU execution, not graphics-card estimates.',
             'See world-comparison.json for each scene, raw measurements, and exact inputs.']
    return '\n'.join(text)+'\n'
