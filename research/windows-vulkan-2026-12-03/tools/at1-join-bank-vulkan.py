"""Join display-bank scopes to Vulkan calls measured on the same QPC clock."""

import argparse
from csv import DictReader
import json
from pathlib import Path
from runpy import run_path


HITCH = run_path(str(Path(__file__).with_name('at1-analyze-hitches.py')))
SCOPES = {
    'display-bank-allocate-float-depth',
    'display-bank-allocate-integer-depth',
    'display-bank-allocate-depth-snapshot',
    'display-bank-allocate-color',
    'display-bank-allocate-view-uniform',
    'display-bank-write-view-uniform',
    'display-bank-make-gen',
    'display-bank-fork-sealed-color',
    'display-bank-bind-target',
    'display-bank-rebind',
    'display-bank-record-clear',
    'display-bank-flush-batch',
}


def join(root, source):
    run, native = HITCH['TRIALS']['read_native'](root)
    if run['exit_code'] or run['private_launch']['qpc_frequency_hz'] != 10_000_000:
        raise ValueError(f'{root}: expected a complete PLAYER run and 10 MHz QPC')
    with (root / 'wsi.csv').open(newline='', encoding='utf-8-sig') as file:
        receipts = list(DictReader(file))
    if not any(row['api'] in ('vkAcquireNextImageKHR', 'vkAcquireNextImage2KHR') for row in receipts):
        raise ValueError(f'{root}: Vulkan timing layer did not record acquisition')
    apis = []
    for row in receipts:
        begin, end = int(row['begin_qpc']) * 100, int(row['end_qpc']) * 100
        apis.append((begin, end, {'api': row['api'], 'tid': int(row['tid']),
                                'ms': HITCH['ns_to_ms'](end - begin),
                                'result': int(row['result']), 'detail': int(row['image'])}))
    scopes = set()
    for line in native:
        event = HITCH['EVENT'].fullmatch(line)
        if not event:
            continue
        _, phase, route, frame, a, b, _, begin, end = event.groups()
        if phase in SCOPES and route == 'window' and int(frame) == source and int(end) > int(begin):
            scopes.add((int(begin), int(end), phase, int(a), int(b)))
    if not scopes:
        raise ValueError(f'{root}: display-bank intervals missing for source {source}')
    return [{'phase': phase, 'a': a, 'b': b, 'ms': HITCH['ns_to_ms'](end - begin),
             'contained_vulkan_calls': [call | {'offset_ms': HITCH['ns_to_ms'](start - begin)}
                                        for start, finish, call in apis if begin <= start < finish <= end]}
            for begin, end, phase, a, b in sorted(scopes)]


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture_dirs', type=Path, nargs='+')
    parser.add_argument('--source', type=int, default=8)
    args = parser.parse_args()
    print(json.dumps({str(root): join(root, args.source) for root in args.capture_dirs}, indent=2))
