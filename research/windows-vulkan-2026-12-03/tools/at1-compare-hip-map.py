"""Join map scene-copy counts, acknowledged sources and tracked GPU submissions."""

import argparse
from collections import defaultdict
import json
from pathlib import Path
import re
from runpy import run_path


TRIALS = run_path(str(Path(__file__).with_name('at1-compare-trials.py')))
GPU = re.compile(r'^\[at1-gpu-queue\] submit=(\d+) elapsed_ns=(\d+)$')
STOP = re.compile(r'^\[ee\] stopped after (\d+) frames, (\d+) cycles: frame limit reached$')
FIRST, LAST = 2730, 2800


def one(root):
    run, native = TRIALS['read_native'](root)
    if run['exit_code'] or '[at1-tail] event limit reached' in native:
        raise ValueError(f'{root}: map replay failed or trace was truncated')
    stop = next((match for line in native if (match := STOP.fullmatch(line))), None)
    if not stop or int(stop[1]) != 2810:
        raise ValueError(f'{root}: incomplete map replay')
    timings = {int(hit[1]): int(hit[2])/1e6 for line in native if (hit := GPU.fullmatch(line))}
    display = TRIALS['analyze'](root, (FIRST, LAST))
    gpu_active = {row['frame']: row.get('presentmon_gpu_active_ms') for row in display['phase_rows']}
    phases = defaultdict(lambda: defaultdict(list))
    for line in native:
        if match := TRIALS['TAIL'].fullmatch(line):
            kind, frame, a, b, first, last = match.groups()
            phases[int(frame)][kind].append(tuple(map(int, (a, b, first, last))))
    heavy, light = [], []
    for frame in range(FIRST, LAST + 1):
        events = phases[frame]
        submissions = events['submission-index']
        if not submissions:
            raise ValueError(f'{root}: missing frame {frame} GPU submission IDs')
        if len(events['host-encode']) != 1:
            raise ValueError(f'{root}: missing or duplicate frame {frame} host encoding')
        encoded, _, started, ended = events['host-encode'][0]
        copies = events['scene-world-effect-copy']
        receipts = [timings.get(submit[0]) for submit in submissions]
        row = {'source': frame, 'world_copies': sum(copy[0] for copy in copies),
               'world_copy_bytes': sum(copy[1] for copy in copies), 'host_encode_ms': (ended-started)/1e6,
               'tracked_gpu_ms': sum(receipts) if None not in receipts else None,
               'presentmon_gpu_active_ms': gpu_active.get(frame)}
        (heavy if encoded else light).append(row)
    return {'sha256': run['runner_sha256'], 'ee_cycles': int(stop[2]), 'route': run['route'],
            'display_counts': display['counts'], 'display_modes': display['display_modes'], 'display_rates': display['rates'],
            'display_timing_ms': display['distributions_ms'], 'ee_timing_ms': display['ee_timing_ms'],
            'rendered_sources': heavy, 'no_new_scene_commands': light,
            'rendered_source_stats': {key: TRIALS['distribution']([row[key] for row in heavy if row[key] is not None])
                                      for key in ('world_copies', 'world_copy_bytes', 'host_encode_ms',
                                                  'tracked_gpu_ms', 'presentmon_gpu_active_ms')}}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture_dirs', type=Path, nargs='+')
    args = parser.parse_args()
    data = {str(capture): one(capture) for capture in args.capture_dirs}
    if len({(arm['ee_cycles'], json.dumps(arm['route'], sort_keys=True)) for arm in data.values()}) != 1:
        raise ValueError('Map replay workload changed')
    print(json.dumps(data, indent=2))
