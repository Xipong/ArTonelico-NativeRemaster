"""Verify same-EXE replay arms before comparing source and display timing."""

import argparse
import json
from pathlib import Path
import re
from runpy import run_path


METHOD = run_path(str(Path(__file__).with_name('at1-compare-trials.py')))
EE_STOP = re.compile(r'^\[ee\] stopped after (\d+) frames, (\d+) cycles: frame limit reached$')
WORK_KEYS = ('source_objects', 'visible_objects', 'direct_draw_calls', 'coverage_passes', 'indirect_api_calls')


def scene_work(lines, first, last):
    scenes = {}
    for line in lines:
        if not line.startswith('[draw-frame] route=source '):
            continue
        fields = {key: int(value) for key, value in re.findall(r'(\w+)=(\d+)', line)}
        source = fields['source']
        if first <= source <= last:
            if source in scenes:
                raise ValueError(f'Duplicate canonical source draw receipt {source}')
            scenes[source] = tuple(fields[key] for key in WORK_KEYS)
    return scenes


def qualify(arms, first, last):
    settings = None
    results = {}
    timing_parity = True
    present_mode_sets = []
    workload = []
    ee_counts = {}
    for arm in arms:
        report, lines = METHOD['read_native'](arm)
        stops = [matched.groups() for line in lines if (matched := EE_STOP.fullmatch(line))]
        if len(stops) != 1:
            raise ValueError(f'No unique end-of-route EE receipt in {arm}')
        settings_now = tuple(report[key] for key in ('runner_sha256', 'qa_card_seed_sha256', 'route', 'presentation_settings', 'adapter'))
        ticks, cycles = map(int, stops[0])
        config = settings_now, ticks
        if settings is None:
            settings = config
        elif settings != config:
            raise ValueError(f'Replay workload or PLAYER differs in {arm}')
        ee_counts[str(arm)] = cycles
        workload.append(scene_work(lines, first, last))
        analysis = METHOD['analyze'](arm, (first, last))
        present_mode_sets.append(set(analysis['display_modes']))
        if analysis['counts']['displayed_unique_originals'] != last - first + 1:
            timing_parity = False
        if analysis['counts']['unmatched_present_starts']:
            timing_parity = False
        results[str(arm)] = analysis
    timing_parity &= all(len(modes) == 1 and modes == present_mode_sets[0] for modes in present_mode_sets)
    workload_parity = all(scene == workload[0] and len(scene) == last - first + 1 for scene in workload)
    return {'strict_display_parity': timing_parity, 'scored_scene_workload_parity': workload_parity,
            'ee_ticks': settings[1], 'ee_cycles_by_arm': ee_counts, 'strict_ee_cycle_parity':len(set(ee_counts.values())) == 1,
            'display': results}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture_dirs', type=Path, nargs='+')
    parser.add_argument('--window', nargs=2, type=int, default=(1420, 1533))
    args = parser.parse_args()
    print(json.dumps(qualify(args.capture_dirs, *args.window), indent=2))
