#!/usr/bin/env python3
"""Compare existing native frame logs, without launching a game or changing settings.

Input is frame-timing.txt or the probe-evidence.zip that contains it. Percentiles
use nearest rank. CPU is summed process CPU, NOT GPU time or a wall remainder.
The logged audio_ms is queued sound duration, not audio processing cost.
"""
from __future__ import annotations
import argparse
import hashlib
import json
import math
from pathlib import Path
import statistics
import zipfile

COLUMNS = ('frame', 'wall_ms', 'cpu_ms', 'wait_window_ms', 'wait_sound_ms',
           'shapes', 'interpreted', 'audio_ms')
INTEGER_COLUMNS = {'frame', 'shapes', 'interpreted'}


def load(path: Path) -> dict[int, dict]:
    if path.suffix.lower() == '.zip':
        with zipfile.ZipFile(path) as archive:
            members = [n for n in archive.namelist() if Path(n).name == 'frame-timing.txt']
            if len(members) != 1:
                raise ValueError('exactly one frame-timing.txt required: '+str(path))
            text = archive.read(members[0]).decode('utf-8')
    else:
        text = path.read_text(encoding='utf-8')
    lines = text.splitlines()
    if not lines or tuple(lines[0].split()) != COLUMNS:
        raise ValueError('unexpected frame-log header: '+str(path))
    rows = {}
    for line in lines[1:]:
        fields = line.split()
        if len(fields) != len(COLUMNS):
            raise ValueError('incomplete frame row: '+line)
        row = {key: (int(value) if key in INTEGER_COLUMNS else float(value))
               for key, value in zip(COLUMNS, fields)}
        if any(not math.isfinite(v) or v < 0 for v in row.values()) or row['frame'] == 0:
            raise ValueError('invalid frame metrics: '+line)
        frame = row['frame']
        if frame in rows or (rows and frame != next(reversed(rows))+1):
            raise ValueError('duplicate/noncontiguous frame: '+str(frame))
        rows[frame] = row
    if not rows:
        raise ValueError('no frame samples')
    return rows


def summarize(rows: dict[int, dict], start: int, end: int) -> dict:
    selected = [row for frame, row in rows.items() if start <= frame <= end]
    if not selected:
        raise ValueError('empty requested frame range')
    wall = sorted(row['wall_ms'] for row in selected)
    count = len(selected)
    return {
        'first_frame': selected[0]['frame'], 'last_frame': selected[-1]['frame'],
        'samples': count,
        'wall_median_ms': statistics.median(wall),
        'wall_p95_ms': wall[math.ceil(count*.95)-1],
        'wall_p99_ms': wall[math.ceil(count*.99)-1],
        'wall_max_ms': wall[-1],
        'wall_total_ms': sum(wall),
        'process_cpu_total_ms': sum(row['cpu_ms'] for row in selected),
        'wait_window_total_ms': sum(row['wait_window_ms'] for row in selected),
        'wait_sound_total_ms': sum(row['wait_sound_ms'] for row in selected),
        'over_33_33_ms': sum(ms > 1000/30 for ms in wall),
        'over_50_ms': sum(ms > 50 for ms in wall),
        'over_100_ms': sum(ms > 100 for ms in wall),
        'shapes': sum(row['shapes'] for row in selected),
        'interpreted': sum(row['interpreted'] for row in selected),
    }


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--before', type=Path, required=True)
    p.add_argument('--after', type=Path, required=True)
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--range', action='append', dest='ranges', default=[])
    a = p.parse_args()
    before, after = load(a.before), load(a.after)
    if before.keys() != after.keys():
        raise ValueError('before/after frame identities differ')
    ranges = a.ranges or [f'{next(iter(before))}:{next(reversed(before))}']
    result = {'percentiles': 'nearest rank',
              'scope': 'logged refresh intervals only; process CPU is not GPU time; workload counts retained',
              'sources': {label: {'path': str(path), 'sha256': hashlib.file_digest(path.open('rb'), 'sha256').hexdigest()}
                          for label, path in [('before', a.before), ('after', a.after)]},
              'ranges': {}}
    for name in ranges:
        first, last = map(int, name.split(':'))
        if not 1 <= first <= last or first not in before or last not in before:
            raise ValueError('range endpoints not in capture: '+name)
        b, c = summarize(before, first, last), summarize(after, first, last)
        # Equal totals can conceal a missed draw followed by a double draw.
        shape_mismatches = sum(before[i]['shapes'] != after[i]['shapes']
                               for i in range(first, last + 1))
        result['ranges'][name] = {'before': b, 'after': c,
                                 'same_shapes': shape_mismatches == 0,
                                 'frames_with_different_shape_counts': shape_mismatches}
    a.output.parent.mkdir(parents=True, exist_ok=True)
    a.output.write_text(json.dumps(result, ensure_ascii=False, indent=2)+'\n', encoding='utf-8')
    print(json.dumps(result, ensure_ascii=False, indent=2))


if __name__ == '__main__':
    main()
