#!/usr/bin/env python3
"""Compare completed PLAYER processes and Vulkan queue work for one scripted route."""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import re
import statistics
import subprocess
import sys
import zipfile

from compare_frame_timing import compare_pipeline, load_source_ack_trace
from probe_portable import boot_source

PROBE = Path(__file__).with_name('probe_portable.py')


def digest(path):
    with path.open('rb') as data:
        return hashlib.file_digest(data, 'sha256').hexdigest()


def checked_build(root, revision):
    receipt = json.loads((root / 'build-receipt.json').read_bytes())
    if 'source_sha' in receipt:  # GitHub Actions runtime installed in a PLAYER
        source = receipt['source_sha']
        exe = receipt['files']['ArTonelico.exe']
    else:  # Local build_windows.py payload
        if receipt['status'] != 'built' or receipt['runtime_source']['modified_files']:
            raise ValueError(f'{root}: clean completed build required')
        source = receipt['runtime_revision']
        exe = receipt['payload']['ArTonelico.exe']['sha256']
    if (not re.fullmatch(r'[a-f0-9]{40}', revision) or source != revision
            or digest(root / 'ArTonelico.exe') != exe):
        raise ValueError(f'{root}: source or executable differs from build receipt')
    return {'source': source, 'exe_sha256': exe, 'receipt_sha256': digest(root / 'build-receipt.json')}


def run_probe(root, directory, common, extra):
    run, out = directory / 'run', directory / 'out'
    run.mkdir(parents=True)
    out.mkdir()
    env = dict(os.environ, AGENT_RUN_DIR=str(run.resolve()), AGENT_OUT_DIR=str(out.resolve()))
    with (out / 'probe.log').open('w') as log:
        subprocess.run([sys.executable, PROBE, '--root', root, *common, *extra],
                       env=env, stdout=log, check=True)
    return out / 'public-probe.zip'


def output_evidence(path, build, frames=()):
    with zipfile.ZipFile(path) as archive:
        run = json.loads(archive.read('public-probe.json'))
        if run['exit_code'] or run['runner_sha256'] != build['exe_sha256'] or run['evidence_error']:
            raise ValueError(f'{path}: failed run or wrong PLAYER')
        stats = run['presentation_statistics']
        if not stats.get('presents') or stats['ee'] != run['observed_frames']:
            raise ValueError(f'{path}: incomplete presentation counters')
        settings = {k: run[k] for k in ('route', 'audio_output', 'gpu_backend', 'language', 'adapter',
                                         'hd_disabled', 'qa_card_seed_sha256', 'presentation_settings',
                                         'surface_presentation', 'observed_frames')}
        settings['pack'] = (run['resource_pack'] or {}).get('sha256')
        pixels = {}
        for item in run['presented_frames']:
            from PIL import Image
            frame = item['source_frame']
            with archive.open(item['file']) as source, Image.open(source) as image:
                if list(image.size) != item['size'] or frame in pixels:
                    raise ValueError(f'{path}: invalid drawable {frame}')
                pixels[frame] = (item['size'], item['source_size'], item['viewport'],
                                 hashlib.sha256(image.convert('RGB').tobytes()).hexdigest())
        if set(pixels) != set(frames):
            raise ValueError(f'{path}: missing or unexpected drawable')
    return settings, pixels, stats['presents']


def check_pair(paths, builds, capture_settings):
    result = compare_pipeline(paths['cpu'], paths['gpu'])
    for mode, pair in paths.items():
        outcomes = []
        for label, path in pair.items():
            settings, _, presents = output_evidence(path, builds[label])
            if settings != capture_settings:
                raise ValueError(f'{path}: timing settings differ from captured route')
            events, _, _ = load_source_ack_trace(path)
            outcomes.append((presents, [frame for frame, _ in events]))
            result['runs'][label][mode]['presents'] = presents
        if outcomes[0] != outcomes[1]:
            raise ValueError(f'{mode}: A/B delivered different presents or source-frame sequences')
    return result['runs']


def cost_ratios(pairs):
    ratios = {}
    for mode, key in (('cpu', 'process_cpu_seconds'), ('gpu', 'gpu_queue_sum_ms')):
        samples = []
        for pair in pairs:
            before, after = (pair[label][mode][key] for label in ('before', 'after'))
            if any(not math.isfinite(v) or v <= 0 for v in (before, after)):
                raise ValueError(f'invalid {key}')
            samples.append(before / after)
        ratios[key] = statistics.median(samples)
    return ratios


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for label in ('before', 'after'):
        parser.add_argument('--' + label, type=Path, required=True, help='PLAYER with its build-receipt.json')
        parser.add_argument('--' + label + '-sha', required=True)
    parser.add_argument('--game-data', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True, help='new evidence directory')
    parser.add_argument('--frames', type=int, required=True)
    parser.add_argument('--present-frame', type=int, action='append', required=True)
    parser.add_argument('--press', action='append', default=[])
    parser.add_argument('--resource-pack', type=Path)
    parser.add_argument('--qa-card-evidence', type=Path)
    parser.add_argument('--width', type=int, default=2560)
    parser.add_argument('--height', type=int, default=1440)
    parser.add_argument('--render-percent', type=int, choices=(50, 75, 100, 125, 150, 200), default=100)
    parser.add_argument('--fps-limit', type=int, default=60)
    parser.add_argument('--timeout', type=int, default=600)
    parser.add_argument('--pairs', type=int, default=3)
    parser.add_argument('--factor', type=float, default=10)
    a = parser.parse_args()
    if a.pairs < 1 or not math.isfinite(a.factor) or a.factor <= 0:
        parser.error('provide a positive pair count and finite positive reduction factor')
    roots = {'before': a.before, 'after': a.after}
    builds = {label: checked_build(root, getattr(a, label + '_sha')) for label, root in roots.items()}
    source = boot_source(a.before, a.game_data)
    common = ['--route', '--frames', str(a.frames), '--timeout', str(a.timeout),
              '--game-data', source, '--width', str(a.width), '--height', str(a.height),
              '--render-percent', str(a.render_percent), '--widescreen', '1', '--fullscreen', '0', '--skip-opening', '1',
              '--present-mode', 'fifo', '--fps-limit', str(a.fps_limit), '--frame-latency', '0', '--real-audio']
    common += ['--resource-pack', a.resource_pack] if a.resource_pack else ['--no-hd', '--language', 'japanese']
    if a.qa_card_evidence:
        common += ['--qa-card-evidence', a.qa_card_evidence]
    for press in a.press:
        common += ['--press', press]
    a.output.mkdir(parents=True, exist_ok=False)
    captures = {}
    for label, root in roots.items():
        extra = [arg for frame in a.present_frame for arg in ('--present-frame', str(frame))]
        path = run_probe(root, a.output / label / 'capture', common, extra)
        captures[label] = output_evidence(path, builds[label], a.present_frame)[:2]
    if captures['before'] != captures['after']:
        raise ValueError('route, settings, drawable dimensions or decoded pixels differ')
    settings, pixels = captures['before']
    pairs = []
    for index in range(a.pairs):
        paths = {}
        for mode in ('cpu', 'gpu'):
            paths[mode] = {}
            order = tuple(roots) if (index + (mode == 'gpu')) % 2 == 0 else tuple(reversed(roots))
            for label in order:
                paths[mode][label] = run_probe(roots[label], a.output / label / f'{mode}-{index+1}',
                                               common, ['--pipeline-timing', mode])
        pairs.append(check_pair(paths, builds, settings))
    ratios = cost_ratios(pairs)
    result = {'builds': builds, 'settings': settings, 'captured_pixels': pixels, 'pairs': pairs,
              'median_paired_speedup': ratios, 'required_factor': a.factor, 'passed': min(ratios.values()) >= a.factor}
    (a.output / 'comparison.json').write_text(json.dumps(result, indent=2) + '\n')
    print(json.dumps({'median_paired_speedup': ratios, 'passed': result['passed']}))
    return 0 if result['passed'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
