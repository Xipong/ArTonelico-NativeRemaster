#!/usr/bin/env python3
"""Compare immutable baseline/candidate renderers with pixel interlock off and on.

Software Vulkan checks pixels and command work only. Hardware timing requires
an actual GPU and an enabled interlock capability in both requested-on cells.
"""
from __future__ import annotations

import argparse
import io
import json
import os
from pathlib import Path
import re
import shutil
from statistics import median
import subprocess
import sys
import tarfile

from benchmark_native_pc_world import (
    ROOT, RUNNER, BATTLE_SCENES, battle_pixel_receipts, digest,
    fixture_library_digest, git, gpu_work_counts, gpu_work_delta, run, submission_times,
)

PIXEL_CASES = (
    'native-map-interlock', 'native-pc-materials', 'native-field-extrapolated-feedback',
    'native-pc-field-local-feedback', 'native-pc-rectangle-feedback',
    'native-pc-depth-domain', 'native-pc-transitions',
    'native-interlock-depth-publication',
    'native-ct24-sprite-interlock',
    'native-source-seed-receipt',
)
CAP_KEYS = {'device_type', 'vendor_id', 'device_id', 'api_version', 'interlock',
            'local_read', 'map_pipeline', 'field_pipeline', 'screen_pipeline'}


def capabilities(output):
    lines = [line for line in output.splitlines() if line.startswith('INTERLOCK_CAPS ')]
    if len(lines) != 1:
        raise ValueError('Expected exactly one native interlock capability receipt')
    pairs = [part.split('=', 1) for part in lines[0].split()[1:]]
    result = {key: int(value) for key, value in pairs}
    if len(result) != len(pairs) or result.keys() != CAP_KEYS:
        raise ValueError('Incomplete native interlock capability receipt')
    if any(result[key] not in (0, 1) for key in CAP_KEYS - {'device_type', 'vendor_id', 'device_id', 'api_version'}):
        raise ValueError('Invalid native interlock capability')
    return result


def timing_unavailable(cells):
    if any(cell['capabilities']['device_type'] not in (1, 2) for cell in cells):
        return 'physical GPU unavailable; software/unknown devices validate pixels and command work only'
    if any(not cell['capabilities']['interlock'] for cell in cells if cell['interlock_requested'] == 1):
        return 'requested-on interlock was unavailable; no interlock performance comparison'
    return None


def storage_draws(output):
    values = re.findall(r'^INTERLOCK_DRAW_WITNESS storage_draws=(\d+)$', output, re.M)
    if len(values) != 1:
        raise ValueError('Missing actual interlock draw witness')
    return int(values[0])


def pixel_witnesses(output):
    witnesses = [line for line in output.splitlines()
                 if line.startswith(('PASS ', 'SKIP ', 'Map ', 'Field '))]
    verdicts = [line for line in witnesses if line.startswith(('PASS ', 'SKIP '))]
    if not verdicts:
        raise ValueError('Pixel fixture did not report an executed oracle or an explicit skip')
    return ('passed' if any(line.startswith('PASS ') for line in verdicts) else 'skipped'), witnesses


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--baseline', required=True, help='immutable baseline Git revision')
    parser.add_argument('--candidate', default='HEAD', help='immutable candidate Git revision')
    parser.add_argument('--baseline-sdk', type=Path, required=True)
    parser.add_argument('--candidate-sdk', type=Path, required=True)
    parser.add_argument('--out', type=Path, required=True, help='new directory outside the checkout')
    parser.add_argument('--software-vulkan', action='store_true')
    parser.add_argument('--vulkan-icd', default=os.environ.get('VK_DRIVER_FILES') or os.environ.get('VK_ICD_FILENAMES'))
    parser.add_argument('--timings', action='store_true', help='also measure physical GPU queue execution per World frame')
    parser.add_argument('--warmup', type=int, default=2, help='four-frame warmup batches')
    parser.add_argument('--samples', type=int, default=5, help='four-frame measured batches per process')
    parser.add_argument('--repeats', type=int, default=2, help='fresh processes with reversed cell order on alternate repeats')
    parser.add_argument('--fixture', choices=PIXEL_CASES, action='append')
    parser.add_argument('--scene', choices=BATTLE_SCENES, action='append')
    parser.add_argument('--build-jobs', type=int, choices=range(1, 4), default=3)
    args = parser.parse_args()
    if not (1 <= args.warmup <= 20 and 1 <= args.samples <= 100 and 2 <= args.repeats <= 10):
        parser.error('warmup 1..20, samples 1..100 and repeats 2..10 required')
    revisions = [git('rev-parse', '--verify', '--end-of-options', value + '^{commit}').decode().strip()
                 for value in (args.baseline, args.candidate)]
    if revisions[0] == revisions[1]:
        parser.error('baseline and candidate must differ')
    out = args.out.resolve()
    if out.is_relative_to(ROOT):
        parser.error('--out must be outside the source checkout')
    out.mkdir(parents=True, exist_ok=False)
    env = {key: value for key, value in os.environ.items() if not key.startswith(('AT1_', 'PS2_', 'VK_'))}
    env.update(PS2_TILE_THREAD='0', PS2_RENDER_PERCENT='100')
    for key in ('VK_LAYER_PATH', 'AT1_VK_VALIDATION'):
        if key in os.environ:
            env[key] = os.environ[key]
    if args.vulkan_icd:
        env['VK_DRIVER_FILES'] = args.vulkan_icd
    if args.software_vulkan:
        env['AT1_TEST_SOFTWARE_ADAPTER'] = '1'
    fixtures = tuple(dict.fromkeys(args.fixture or PIXEL_CASES))
    scenes = tuple(dict.fromkeys(args.scene or BATTLE_SCENES))
    harness = out / 'harness'
    shutil.copytree(ROOT / 'tests', harness, ignore=shutil.ignore_patterns('__pycache__', '.pytest_cache', '*.pyc'))
    harness_hash = digest(b''.join(str(path.relative_to(harness)).encode() + b'\0' + path.read_bytes()
                                   for path in sorted(harness.rglob('*')) if path.is_file()))
    report = dict(revisions=revisions, harness_sha256=harness_hash, sources={}, cells=[],
                  fixtures=fixtures, scenes=scenes, texture_inputs='fixed procedural stress reconstructions',
                  performance=dict(status='not_requested', samples=[]), status='started')
    binaries, sources, sdk_hashes = {}, {}, {}
    pixel_receipts = {}
    identity = None
    try:
        for revision, sdk in zip(revisions, (args.baseline_sdk, args.candidate_sdk)):
            source = out / revision[:12]
            source.mkdir()
            archive = git('archive', '--format=tar', revision, 'native', 'upstream/runtime', 'tools/windows_toolchain.py')
            report['sources'][revision] = digest(archive)
            with tarfile.open(fileobj=io.BytesIO(archive)) as tar:
                tar.extractall(source, filter='data')
            shutil.copytree(harness, source / 'tests')
            sdk = sdk.resolve(strict=True)
            library = sdk / 'lib/libat1_vulkan.so'
            receipt = json.loads((sdk / 'build-receipt.json').read_text())
            manifest = {path.relative_to(source).as_posix(): digest(path.read_bytes())
                        for path in (source / 'upstream/runtime/engine/vulkan').rglob('*') if path.is_file()}
            if manifest != receipt['sources']:
                raise ValueError(f'Vulkan SDK does not match source revision {revision}')
            sdk_hashes[revision] = fixture_library_digest(sdk, library.name, receipt)
            obj = source / 'obj'
            run([sys.executable, str(source / RUNNER), '--build-only', '--optimize', '--build-jobs', str(args.build_jobs)],
                cwd=source, env=env | {'AGENT_OBJ_DIR': str(obj), 'AT1_LINUX_VULKAN_ROOT': str(sdk)},
                log=source / 'build.log', timeout=900)
            binaries[revision] = obj / 'native-motion-prefix'
            sources[revision] = source
            for mode in (0, 1):
                runtime = source / f'interlock-{mode}'
                runtime.mkdir(mode=0o700)
                selected = env | {'AT1_VK_PIXEL_INTERLOCK': str(mode), 'XDG_RUNTIME_DIR': str(runtime),
                                  'XDG_CACHE_HOME': str(runtime / 'cache')}
                def execute(case, name):
                    return run([str(binaries[revision]), *case], cwd=source, env=selected,
                               log=runtime / name, timeout=300)
                probe = execute(['native-interlock-capabilities'], 'capabilities.log')
                caps = capabilities(probe.stdout)
                adapter = next((line for line in probe.stderr.splitlines() if line.startswith('[gpu] Vulkan:')), '')
                device = tuple(caps[key] for key in ('device_type', 'vendor_id', 'device_id', 'api_version'))
                if not adapter or (identity is not None and device != identity):
                    raise ValueError('Missing or changed Vulkan device identity')
                identity = device
                if mode == 0 and caps['interlock']:
                    raise ValueError('AT1_VK_PIXEL_INTERLOCK=0 did not disable interlock')
                cell = dict(revision=revision, interlock_requested=mode, capabilities=caps, adapter=adapter,
                            interlock_execution='not_observed' if caps['interlock'] else 'unavailable' if mode else 'disabled',
                            interlock_storage_draws=0,
                            world_route='ordered-local-read' if caps['local_read'] else
                                        'pixel-interlock' if caps['interlock'] and caps['map_pipeline'] else 'portable',
                            binary_sha256=digest(binaries[revision].read_bytes()), vulkan_sha256=sdk_hashes[revision],
                            pixels=[], gpu_work=[])
                report['cells'].append(cell)
                for case in fixtures:
                    result = execute([case], case + '.log')
                    observed = storage_draws(result.stdout)
                    cell['interlock_storage_draws'] += observed
                    status, witnesses = pixel_witnesses(result.stdout)
                    cell['pixels'].append(dict(fixture=case, status=status,
                                               interlock_storage_draws=observed,
                                               witnesses=witnesses))
                    print(revision[:12], mode, case, 'SKIP' if status == 'skipped' else 'PASS', flush=True)
                for scene in scenes:
                    result = execute(['battle-effects-work', scene, '-'], scene + '-work.log')
                    pixels = battle_pixel_receipts(result.stdout)
                    if pixel_receipts.setdefault(scene, pixels) != pixels:
                        raise ValueError(f'{scene}: RGBA/D32 differ across revisions or interlock modes')
                    observed = storage_draws(result.stdout)
                    cell['interlock_storage_draws'] += observed
                    cell['gpu_work'].append(dict(scene=scene, pixels=pixels, interlock_storage_draws=observed,
                                                counts=gpu_work_counts(result.stdout, 4)))
                if cell['interlock_storage_draws']:
                    if not caps['interlock']:
                        raise ValueError('Storage interlock draw observed while capability was disabled')
                    cell['interlock_execution'] = 'observed'
        report['comparison'] = [dict(scene=scene, interlock=mode, metrics=gpu_work_delta(*(
            next(work['counts'] for work in cell['gpu_work'] if work['scene'] == scene)
            for cell in report['cells'] if cell['interlock_requested'] == mode))) for mode in (0, 1) for scene in scenes]
        reason = timing_unavailable(report['cells'])
        report['performance']['reason'] = reason
        if args.timings and reason:
            report['performance']['status'] = 'unavailable'
        elif args.timings:
            report['performance'].update(status='measured', metric='physical GPU queue milliseconds per World frame',
                                         warmup_batches=args.warmup, sample_batches=args.samples, frames_per_batch=4)
            for repeat in range(args.repeats):
                for cell in report['cells'][::(-1 if repeat % 2 else 1)]:
                    revision, mode = cell['revision'], cell['interlock_requested']
                    source = sources[revision]
                    runtime = source / f'interlock-{mode}'
                    for scene in scenes:
                        result = run([str(binaries[revision]), 'battle-effects-bench', scene, '-',
                                      str(args.warmup), str(args.samples)], cwd=source,
                                     env=env | {'AT1_VK_PIXEL_INTERLOCK': str(mode), 'AT1_VK_QUEUE_TIMING': '1',
                                                'XDG_RUNTIME_DIR': str(runtime), 'XDG_CACHE_HOME': str(runtime / 'cache')},
                                     log=runtime / f'{scene}-timing-{repeat}.log', timeout=300)
                        if cell['adapter'] not in result.stderr.splitlines():
                            raise ValueError('Vulkan device or enabled capabilities changed during timing')
                        observed = storage_draws(result.stdout)
                        expected = next(work['interlock_storage_draws'] for work in cell['gpu_work']
                                        if work['scene'] == scene)
                        if bool(observed) != bool(expected):
                            raise ValueError(f'{scene}: storage interlock route changed during timing')
                        times = submission_times(result.stdout, result.stderr, 4, args.samples)
                        report['performance']['samples'].append(dict(revision=revision, interlock=mode,
                            scene=scene, repeat=repeat, frame_ms=times, median_ms=median(times),
                            interlock_storage_draws=observed,
                            interlock_execution='observed' if observed else 'not_observed' if mode else 'disabled',
                            workload='storage-interlock' if observed else 'ordinary-or-local'))
        report['status'] = 'passed'
    except Exception as error:
        report['status'] = 'failed'
        report['failure'] = str(error)
        raise
    finally:
        (out / 'interlock-comparison.json').write_text(json.dumps(report, indent=2) + '\n')
    print('Pixel/work comparison passed. GPU performance:', report['performance']['status'])
    if report['performance'].get('reason'):
        print(report['performance']['reason'])


if __name__ == '__main__':
    main()
