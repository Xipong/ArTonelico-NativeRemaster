"""Summarize timestamp queries joined to canonical scene and present submissions."""

import argparse
import json
from pathlib import Path
from runpy import run_path
from statistics import StatisticsError, correlation
from zipfile import ZipFile


EVIDENCE = Path(__file__).with_name('gpu-evidence') / 'issue234/tools/analyze_viola.py'
METHOD = run_path(str(EVIDENCE))
GPU_BUDGET_MS = 1000 / 60


def analyze(capture, expected_frames):
    probe = capture / 'game/public-probe.zip'
    with ZipFile(probe) as archive:
        report = json.loads(archive.read('public-probe.json'))
        log = archive.read('native.log').decode(errors='replace').replace('\r\n', '\n')
    if report['exit_code'] or report['observed_frames'] != expected_frames:
        raise ValueError(f'{probe}: incomplete replay, expected {expected_frames} frames')
    joined = METHOD['gpu_frames'](log, {})
    timings = [row['gpu_source_submissions_ms'] for row in joined]
    try:
        lag = correlation(timings[:-1], timings[1:])
    except StatisticsError:
        lag = None
    keys = ('gpu_scene_ms', 'gpu_source_submissions_ms', 'host_encode_ms_traced',
            'acquire_ms_traced', 'oldest_fence_wait_ms_traced', 'direct_draw_calls', 'coverage_passes')
    return {
        'player_sha256': report['runner_sha256'], 'route': report['route'], 'adapter': report['adapter'],
        'n': len(joined), 'metrics': {key: METHOD['distribution'](row[key] for row in joined) for key in keys},
        'gpu_over_16_667_ms': sum(value > GPU_BUDGET_MS for value in timings),
        'lag1_gpu': lag, 'sum_gpu_ms': sum(timings), 'sources': joined,
    }


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture_dirs', type=Path, nargs='+')
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--expected-frames', type=int, default=1580)
    args = parser.parse_args()
    results = {str(capture): analyze(capture, args.expected_frames) for capture in args.capture_dirs}
    args.output.write_text(json.dumps(results, indent=2) + '\n', encoding='utf-8')
    print(json.dumps({arm: {key: value for key, value in data.items() if key != 'sources'}
                      for arm, data in results.items()}, indent=2))
