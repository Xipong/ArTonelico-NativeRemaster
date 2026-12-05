"""Score the Windows retained-color experiment against its matched replay."""

import argparse
from collections import Counter
from csv import DictReader
import json
from pathlib import Path
import re
from runpy import run_path


HITCH = run_path(str(Path(__file__).with_name('at1-analyze-hitches.py')))
STOP = re.compile(r'^\[ee\] stopped after (\d+) frames, (\d+) cycles: frame limit reached$', re.MULTILINE)
SCORED = (9383, 24462, 25981, 27330, 27331)


def analyze(capture):
    run, native = HITCH['TRIALS']['read_native'](capture)
    stop = STOP.search('\n'.join(native))
    if run['exit_code'] or not stop or int(stop[1]) != 31000 or run['private_launch']['qpc_frequency_hz'] != 10_000_000:
        raise ValueError(f'{capture}: expected a complete 31,000-frame PLAYER run')
    if not any(line.startswith('[frame-timing] QA deferred disk flush enabled') for line in native):
        raise ValueError(f'{capture}: frame timing did not defer writes')
    history = HITCH['analyze'](capture, (27325, 27335))
    qpc = {int(ack[1]): int(ack[2]) for line in native if (ack := HITCH['TRIALS']['ACK'].fullmatch(line))}
    with (capture / 'wsi.csv').open(newline='', encoding='ascii') as file:
        calls = list(DictReader(file))
    allocations = [{'begin_ns': int(row['begin_qpc']) * 100, 'end_ns': int(row['end_qpc']) * 100,
                    'bytes': int(row['image']), 'result': int(row['result'])}
                   for row in calls if row['api'] == 'vkAllocateMemory']
    if not allocations or not any(item['api'] == 'vkQueuePresentKHR' for item in calls):
        raise ValueError(f'{capture}: incomplete Vulkan call stream')
    source_intervals = {}
    for frame in SCORED:
        begin, end = qpc[frame - 1], qpc[frame]
        source_intervals[frame] = {'ack_gap_ms': HITCH['ns_to_ms'](end - begin),
                                   'allocations_in_gap': [a | {'duration_ms': HITCH['ns_to_ms'](a['end_ns'] - a['begin_ns'])}
                                                          for a in allocations if begin <= a['begin_ns'] < end]}
    large = Counter(a['bytes'] for a in allocations if a['bytes'] >= 64 * 1024**2)
    return {'player_sha256': run['runner_sha256'], 'ee_cycles': int(stop[2]), 'ee': history['ee_wall_ms'],
            'application_ack': history['application_ack_ms'], 'history': history['history'],
            'ack_gaps_over_30_ms': len(history['application_ack_intervals_over_30_ms']),
            'allocation_count': len(allocations), 'large_blocks_bytes': dict(sorted(large.items())),
            'allocation_sum_ms': HITCH['ns_to_ms'](sum(a['end_ns']-a['begin_ns'] for a in allocations)),
            'source_intervals': source_intervals, 'source_id_gaps': history['source_id_gaps']}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture_dirs', type=Path, nargs=2)
    args = parser.parse_args()
    data = {str(capture): analyze(capture) for capture in args.capture_dirs}
    if len({run['ee_cycles'] for run in data.values()}) != 1:
        raise ValueError('The retained-color comparison changed simulated workload')
    print(json.dumps(data, indent=2))
