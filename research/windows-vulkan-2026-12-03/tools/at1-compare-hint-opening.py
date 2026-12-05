"""Score frame 8 and driver allocation work in a Vulkan memory-policy trial."""

import argparse
from csv import DictReader
import json
from pathlib import Path
import re
from runpy import run_path


HITCH = run_path(str(Path(__file__).with_name('at1-analyze-hitches.py')))
STOP = re.compile(r'^\[ee\] stopped after (\d+) frames, (\d+) cycles: frame limit reached$', re.MULTILINE)
HINT = re.compile(r'^\[at1-vulkan-memory\] QA hint=(.+)$', re.MULTILINE)
MODES = ('Performance', 'MemoryUsage', 'Manual', 'Manual', 'MemoryUsage', 'Performance')


def call_ms(event):
    return HITCH['ns_to_ms']((int(event['end_qpc']) - int(event['begin_qpc'])) * 100)


def analyze(capture, expected):
    run, native = HITCH['TRIALS']['read_native'](capture)
    stop = STOP.search('\n'.join(native))
    if run['exit_code'] or not stop or int(stop[1]) != 240 or run['private_launch']['qpc_frequency_hz'] != 10_000_000:
        raise ValueError(f'{capture}: expected a complete 240-frame PLAYER run')
    hint = HINT.search('\n'.join(native))
    mode = hint[1] if hint else 'Performance'
    if mode.split(' ', 1)[0] != expected:
        raise ValueError(f'{capture}: expected {expected}, observed {mode}')
    history = HITCH['analyze'](capture, (1, 16))
    frame8 = next((frame for frame in history['ee_selected_longest'] if frame['frame'] == 8), None)
    with (capture / 'game/out/frame-timing.txt').open() as file:
        if frame8 is None:
            frame8 = next({'frame': int(row[0]), 'wall_ms': float(row[1])}
                          for line in file if (row := line.split()) and row[0] == '8')
    with (capture / 'wsi.csv').open(newline='', encoding='utf-8-sig') as file:
        api = list(DictReader(file))
    if not any(row['api'] in ('vkAcquireNextImageKHR', 'vkAcquireNextImage2KHR') for row in api):
        raise ValueError(f'{capture}: missing Vulkan API measurements')
    allocs = [{'size_bytes': int(event['image']), 'ms': call_ms(event), 'result': int(event['result'])}
              for event in api if event['api'] == 'vkAllocateMemory']
    maps = [call_ms(event) for event in api if event['api'] == 'vkMapMemory']
    return {'mode': mode, 'ee_cycles': int(stop[2]), 'player_sha256': history['player_sha256'],
            'frame8': frame8, 'ee': history['ee_wall_ms'], 'application_ack': history['application_ack_ms'],
            'allocations_at_least_200_us': allocs, 'allocation_ms': round(sum(event['ms'] for event in allocs), 4),
            'map_times_ms_at_least_200_us': maps}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture_dirs', type=Path, nargs=6)
    args = parser.parse_args()
    data = {str(capture): analyze(capture, expected)
            for capture, expected in zip(args.capture_dirs, MODES, strict=True)}
    if len({(run['player_sha256'], run['ee_cycles']) for run in data.values()}) != 1:
        raise ValueError('Allocator comparison changed the executable or simulated workload')
    print(json.dumps(data, indent=2))
