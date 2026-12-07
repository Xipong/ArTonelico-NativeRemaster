"""One report for CPU, Vulkan, completed batches and actual renderer work."""
import math
import re
from collections import Counter


def frame_rows(output, batch, sample_batches):
    ranges = [(int(a), int(b)) for a, b in re.findall(r'^WORLD_RANGE (\d+) (\d+)$', output, re.M)]
    wanted = [i for a, b in ranges for i in range(a, b+1)]
    found = [(int(n), float(w), float(c)) for n, w, c in
             re.findall(r'^WORLD_FRAME (\d+) (\S+) (\S+)$', output, re.M)]
    if (len(ranges) != sample_batches or any(b-a+1 != batch for a, b in ranges) or
        len(wanted) != len(set(wanted)) or [n for n, _, _ in found] != wanted or
        any(not (math.isfinite(w) and math.isfinite(c) and w > 0 and c >= 0) for _, w, c in found)):
        raise ValueError('Missing or inconsistent per-frame CPU receipt')
    return [dict(ticket=n, encode_submit_wall_ms=w, recording_cpu_ms=c) for n, w, c in found]


def timing_values(legs):
    batches = [sample for leg in legs for sample in leg['samples']]
    frames = [frame for leg in legs for frame in leg['frames']]
    return {
        'recording_cpu_ms': [f['recording_cpu_ms'] for f in frames],
        'encode_submit_wall_ms': [f['encode_submit_wall_ms'] for f in frames],
        'vulkan_submission_ms': [t for leg in legs for t in leg['vulkan_frames_ms']],
        'completion_wall_ms_per_frame_from_batch': [b['queue_completed_ms'] for b in batches],
        'fence_wait_ms_per_frame_from_batch': [b['completion_fence_wait_ms'] for b in batches],
    }


def summarize(values, multiplier=1):
    if not values:
        raise ValueError('Empty timing series')
    sorted_values = sorted(values)
    return dict(samples=len(values), total_ms=math.fsum(values)*multiplier,
                p50=sorted_values[math.ceil(.50*len(values))-1],
                p95=sorted_values[math.ceil(.95*len(values))-1],
                p99=sorted_values[math.ceil(.99*len(values))-1], maximum=sorted_values[-1])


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
        '# Battle benchmark: Hypnos and arena',
        '',
        f"Adapter: {report['measurements'][0]['adapter'].removeprefix('[gpu] Vulkan: ')}",
        f"Full test wall time: {report['test_wall_s']:.1f} s, including building both versions.",
        f"Matched RGBA/D32: {len(report['scenes'])}/{len(report['scenes'])} scenes.",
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
        'vulkan_submission_ms': 'Vulkan timestamp interval',
        'completion_wall_ms_per_frame_from_batch': 'Batch completion / frames',
        'fence_wait_ms_per_frame_from_batch': 'Batch fence wait / frames',
    }
    for key, label in labels.items():
        compare(f'{label} total (ms)', a['time'][key]['total_ms'], b['time'][key]['total_ms'])
        for q in ('p50', 'p95', 'p99', 'maximum'):
            compare(f'{label} {q} (ms)', a['time'][key][q], b['time'][key][q], 3)
    for key in a['gpu_work']:
        compare(key.replace('_', ' '), a['gpu_work'][key], b['gpu_work'][key], 0)
    text += ['', '## Per-scene p95', '',
             '| Scene | Recording CPU (ms) | Vulkan interval (ms) |',
             '|---|---:|---:|']
    for scene in report['battle_summary'][:-1]:
        pairs = [' → '.join(f"{scene[side]['time'][metric]['p95']:.3f}" for side in ('baseline', 'candidate'))
                 for metric in ('recording_cpu_ms', 'vulkan_submission_ms')]
        text.append(f"| {scene['scene']} | {pairs[0]} | {pairs[1]} |")
    text += ['', 'CPU and Vulkan are separate runs and cannot be added into one frame time.',
             'The fence and completion percentiles are over batch averages, not individual frames.',
             'GPU counters are command/work quantities, not instructions or VRAM traffic.',
             'If this is software Vulkan, its queue times are CPU execution, not graphics-card estimates.',
             'See world-comparison.json for each scene, raw measurements, and exact inputs.']
    return '\n'.join(text)+'\n'
