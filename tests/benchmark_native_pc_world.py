#!/usr/bin/env python3
"""Compare source-owned World rendering from two immutable Git source snapshots.

Each binary uses the same pixel oracle/test harness and -O2 production sources.
Pixel and depth checks precede timing. The benchmark measures recording-thread CPU,
encode/submit wall and completion-fence wait. Optional Vulkan queue timestamps
cover the same four submissions in each timed batch.
"""
import argparse
import hashlib
import json
import math
import os
import re
from pathlib import Path
import shutil
import subprocess
import sys
import time
import tarfile
import io

ROOT = Path(__file__).resolve().parents[1]
RUNNER = Path('tests/rendering/presentation/run_native_motion_prefix_vulkan.py')
sys.path.insert(0, str(ROOT / 'tools'))
from build_vulkan import fixture_library_digest
from battle_benchmark_report import frame_rows, summarize_report, summary_markdown

BATTLE_SCENES = ('hypnos-particles', 'arena-feedback')
GPU_WORK_KEYS = frozenset("""
    submits passes rectangle_clears direct_draws direct_vertices indirect_calls indirect_records
    indirect_vertices dispatches workgroups cull_workgroups image_copies copied_texels
    attachment_copy_bytes buffer_copy_bytes
""".split())


def gpu_work_counts(stdout, frames):
    lines = [line for line in stdout.splitlines() if line.startswith('BATTLE_GPU_WORK ')]
    if len(lines) != 1:
        raise ValueError('Expected exactly one GPU work receipt')
    pairs = [part.split('=', 1) for part in lines[0].split()[1:]]
    counts = {key: int(count) for key, count in pairs}
    if (len(pairs) != len(counts) or set(counts) != GPU_WORK_KEYS | {'frames'} or
        counts.pop('frames') != frames or any(n < 0 for n in counts.values()) or
        counts['submits'] != frames or not counts['passes'] or
        not counts['direct_vertices'] + counts['indirect_vertices'] or
        counts['cull_workgroups'] > counts['workgroups']):
        raise ValueError('Incomplete or inconsistent GPU work receipt')
    counts['vertex_inputs'] = counts['direct_vertices'] + counts['indirect_vertices']
    return counts


def gpu_work_delta(before, after):
    if set(before) != set(after):
        raise ValueError('GPU work counter sets differ')
    return {key: dict(before=a, after=b, delta=b-a, percent_change=((b-a)*100/a if a else None))
            for key, a in sorted(before.items()) for b in (after[key],)}


def regression_legs(before, after, *, ratio, floor_ms):
    """Report a regression only if every fresh, order-balanced pair exceeds both limits."""
    if len(before) != len(after) or len(before) < 2:
        raise ValueError('Need at least two matched A/B pairs for a timing gate')
    return all(b > 0 and a / b >= ratio and a - b >= floor_ms
               for b, a in zip(before, after, strict=True))


def digest(data):
    return hashlib.sha256(data).hexdigest()


def git(*args):
    return subprocess.check_output(['git', *args], cwd=ROOT, timeout=60)


def run(command, *, cwd, env, log, timeout=300):
    result = subprocess.run(command, cwd=cwd, env=env, capture_output=True, text=True, timeout=timeout)
    log.write_text(result.stdout + result.stderr)
    if result.returncode or 'Validation Error' in result.stderr or '[at1-vulkan-validation] ERROR:' in result.stderr:
        raise RuntimeError(f'{command[0]} failed ({result.returncode}); see {log}\n'
                           + (result.stdout + result.stderr)[-5000:])
    return result


def submission_times(stdout, stderr, batch, *, per_frame=False):
    durations = {}
    for ticket, elapsed in re.findall(r'^\[at1-gpu-queue\] submit=(\d+) elapsed_ns=(\d+)$', stderr, re.M):
        index = int(ticket)
        if index in durations:
            raise ValueError(f'Duplicate GPU timestamp for submission {index}')
        durations[index] = int(elapsed)
    result = []
    for first, last in re.findall(r'^WORLD_RANGE (\d+) (\d+)$', stdout, re.M):
        first, last = int(first), int(last)
        if last - first + 1 != batch or any(i not in durations for i in range(first, last + 1)):
            raise ValueError(f'Incomplete World submission timestamps for {first}..{last}')
        values = [durations[i] / 1e6 for i in range(first, last + 1)]
        if per_frame:
            result.extend(values)
        else:
            result.append(math.fsum(values) / batch)
    return result


def main():
    test_start = time.perf_counter()
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--baseline', required=True, help='baseline Git revision')
    parser.add_argument('--candidate', default='HEAD', help='candidate Git revision')
    parser.add_argument('--sdk', required=True, type=Path, help='matching Linux Vulkan SDK')
    parser.add_argument('--candidate-sdk', type=Path, help='Vulkan SDK built from candidate when backend changes')
    parser.add_argument('--instances', type=int, default=256, help='World meshes and distinct material inputs')
    parser.add_argument('--out', required=True, type=Path, help='new isolated output directory outside Git')
    parser.add_argument('--cxx', default='g++')
    parser.add_argument('--vulkan-icd', default=os.environ.get('VK_DRIVER_FILES') or os.environ.get('VK_ICD_FILENAMES'))
    parser.add_argument('--software-vulkan', action='store_true')
    parser.add_argument('--queue-timestamps', action='store_true', help='measure GPU timestamps on a timestamp-capable queue')
    parser.add_argument('--warmup', type=int, default=1)
    parser.add_argument('--samples', type=int, default=3)
    parser.add_argument('--repeats', type=int, default=2, help='fresh processes; alternate A/B then B/A')
    parser.add_argument('--battle-effects', action='store_true', help='run both QHD battle stress reconstructions')
    parser.add_argument('--battle-report', action='store_true',
                        help='one A/B report across both battle scenes: pixel checks, work and separate CPU/Vulkan timings')
    parser.add_argument('--gpu-work-only', action='store_true',
                        help='compare renderer command sizes and GPU-produced arguments, without timing')
    parser.add_argument('--effect-data', type=Path, help='optional retail install for pinned Hypnos TIM2 materials')
    parser.add_argument('--max-regression', type=float, help='hardware only: fail when paired p95 grows by this fraction')
    args = parser.parse_args()
    if args.battle_report:
        args.battle_effects = args.queue_timestamps = True
    count_gpu_work = args.gpu_work_only or args.battle_report
    if args.gpu_work_only and (not args.battle_effects or args.queue_timestamps or args.max_regression is not None):
        parser.error('--gpu-work-only requires --battle-effects, without time-based options')
    if args.effect_data and not args.battle_effects:
        parser.error('--effect-data requires --battle-effects')
    if args.max_regression is not None and (
        not args.battle_effects or args.software_vulkan or not args.queue_timestamps or
        args.repeats < 2 or args.samples < 20 or not math.isfinite(args.max_regression) or args.max_regression <= 0
    ):
        parser.error('timing gate requires hardware battle effects, timestamps, >=2 pairs, >=20 samples and a positive fraction')

    if not 1 <= args.instances <= 2200:
        parser.error('instances must be in 1..2200')
    if not (1 <= args.warmup <= 20 and 1 <= args.samples <= 100 and 1 <= args.repeats <= 10):
        parser.error('warmup 1..20, samples 1..100, repeats 1..10 required')
    revisions = [git('rev-parse', '--verify', '--end-of-options', value + '^{commit}').decode().strip()
                 for value in (args.baseline, args.candidate)]
    if revisions[0] == revisions[1]:
        parser.error('baseline and candidate must differ')
    sdk = args.sdk.resolve(strict=True)
    sdks = dict(zip(revisions, (sdk, (args.candidate_sdk or sdk).resolve(strict=True))))
    out = args.out.resolve()
    if out.is_relative_to(ROOT):
        parser.error('--out must be outside the source checkout')
    out.mkdir(parents=True, exist_ok=False)
    scenes = BATTLE_SCENES if args.battle_effects else ('dense',)
    image = '-'
    texture_inputs = dict(kind='procedural') if args.battle_effects else None
    if args.effect_data:
        from battle_effect_inputs import extract_battle_materials
        path = out / 'retail-textures.rgba'
        texture_inputs = extract_battle_materials(args.effect_data, path)
        image = str(path)
    env = {k: v for k, v in os.environ.items() if not k.startswith(('PS2_', 'AT1_', 'VK_'))}
    env.update(CXX=args.cxx,
               PS2_TILE_THREAD='0', PS2_RENDER_PERCENT='100')
    if args.vulkan_icd:
        env['VK_DRIVER_FILES'] = args.vulkan_icd
    if args.software_vulkan:
        env['AT1_TEST_SOFTWARE_ADAPTER'] = '1'
    # Copy one harness before either build. Its exact contents and the source
    # archives are identified independently; a current fixture can test an old
    # production revision without borrowing candidate renderer implementation.
    harness = out / 'harness'
    shutil.copytree(ROOT / 'tests', harness,
                    ignore=shutil.ignore_patterns('__pycache__', '.pytest_cache', '*.pyc'))
    harness_files = sorted(p for p in harness.rglob('*') if p.is_file())
    harness_hash = digest(b''.join(str(p.relative_to(harness)).encode() + b'\0' + p.read_bytes()
                                   for p in harness_files))
    report = dict(revisions=revisions, harness_sha256=harness_hash,
                  vulkan_sha256={}, software_requested=args.software_vulkan,
                  metric='milliseconds per World frame in a four-frame batch', queue_timestamps=args.queue_timestamps,
                  timing_runs="CPU host and Vulkan timestamp legs are separate", warmup_batches=args.warmup, timed_batches=args.samples, iterations_per_batch=4,
                  compiler=subprocess.check_output([args.cxx, '--version'], text=True),
                  scenes=scenes, texture_inputs=texture_inputs,
                  sources={}, pixels=[], measurements=[], stages=[])

    def stage(name, revision, scene, *cmd, **params):
        started = time.perf_counter()
        result = run(*cmd, **params)
        report['stages'].append(dict(stage=name, revision=revision, scene=scene,
                                     wall_s=time.perf_counter()-started))
        return result

    binaries = {}
    if count_gpu_work:
        report['gpu_work'] = []
        report['counted_frames'] = 4
    if args.gpu_work_only:
        for key in ('metric', 'timing_runs', 'warmup_batches', 'timed_batches', 'iterations_per_batch', 'measurements'):
            del report[key]
        report['mode'] = 'gpu-work-only'
    work_adapter = None
    for revision in revisions:
        source = out / revision[:12]
        source.mkdir()
        archive = git('archive', '--format=tar', revision, 'native', 'upstream/runtime', 'tools/windows_toolchain.py')
        report['sources'][revision] = digest(archive)
        with tarfile.open(fileobj=io.BytesIO(archive)) as tar:
            tar.extractall(source, filter='data')
        shutil.copytree(harness, source / 'tests')
        obj = source / 'obj'
        obj.mkdir(mode=0o700)
        sdk = sdks[revision]
        library = (sdk / 'lib/libat1_vulkan.so').resolve(strict=True)
        receipt = json.loads((sdk / 'build-receipt.json').read_text())
        manifest = {p.relative_to(source).as_posix(): digest(p.read_bytes())
                    for p in (source / 'upstream/runtime/engine/vulkan').rglob('*') if p.is_file()}
        report['vulkan_sha256'][revision] = fixture_library_digest(sdk, library.name, receipt)
        if manifest != receipt['sources']:
            raise ValueError(f'Vulkan SDK {sdk} does not match source revision {revision}')
        build_env = env | {'AGENT_OBJ_DIR': str(obj), 'AT1_LINUX_VULKAN_ROOT': str(sdk)}
        stage('build', revision, None,
              ['python3', str(source / RUNNER), '--optimize', '--pc-material-only', '--build-only'],
              cwd=source, env=build_env, log=source / 'build.log', timeout=600)
        binary = obj / 'native-motion-prefix'
        binaries[revision] = binary
        runtime = source / 'runtime'
        runtime.mkdir(mode=0o700)
        run_env = env | {'XDG_RUNTIME_DIR': str(runtime), 'XDG_CACHE_HOME': str(runtime / 'cache')}
        for scene in scenes:
            case = ['battle-effects-work' if count_gpu_work else 'battle-effects-bench', scene, image] if (
                args.battle_effects) else ['native-pc-world-pixels', str(args.instances)]
            result = stage('pixel_and_work' if count_gpu_work else 'pixels', revision, scene,
                           [str(binary), *case], cwd=source, env=run_env,
                           log=source / f'{scene}-pixels.log', timeout=600)
            receipt = next((line for line in result.stdout.splitlines() if line.startswith('WORLD_PIXELS ')), None)
            prior = next((row for row in report['pixels'] if row['scene'] == scene), None)
            if not receipt or (prior and receipt != prior['qhd_attachments']):
                raise RuntimeError(f'{scene} color or depth mismatch at {revision}')
            report['pixels'].append(dict(revision=revision, scene=scene, qhd_attachments=receipt,
                                         binary_sha256=digest(binary.read_bytes()), receipt=result.stdout.splitlines()))
            if count_gpu_work:
                identity = next((line for line in result.stderr.splitlines() if line.startswith('[gpu] Vulkan:')), '')
                if not identity or (work_adapter is not None and work_adapter != identity):
                    raise RuntimeError('Missing or changed Vulkan adapter identity')
                work_adapter = identity
                report['gpu_work'].append(dict(revision=revision, scene=scene, adapter=identity,
                                               counts=gpu_work_counts(result.stdout, report['counted_frames'])))
    if args.gpu_work_only:
        report['comparison'] = [{
            'scene': scene,
            'metrics': gpu_work_delta(*(row['counts'] for row in report['gpu_work'] if row['scene'] == scene))
        } for scene in scenes]
        report['test_wall_s'] = time.perf_counter()-test_start
        (out / 'battle-gpu-work.json').write_text(json.dumps(report, indent=2) + '\n')
        print(json.dumps(report['comparison'], indent=2))
        return
    adapter = work_adapter
    workloads = {}
    for repeat in range(args.repeats):
        for revision in revisions[::(-1 if repeat % 2 else 1)]:
            source = binaries[revision].parents[1]
            runtime = source / f'timing-{repeat + 1}'
            runtime.mkdir(mode=0o700)
            for scene in scenes:
                case = ['battle-effects-bench', scene, image, str(args.warmup), str(args.samples)] if args.battle_effects else [
                    'native-pc-world-bench', str(args.warmup), str(args.samples), str(args.instances)]
                result = stage('host_timing', revision, scene, [str(binaries[revision]), *case], cwd=source,
                             env=env | {'XDG_RUNTIME_DIR': str(runtime), 'XDG_CACHE_HOME': str(source / 'runtime/cache')},
                             log=source / f'{scene}-timing-{repeat + 1}.log')
                identity = next((line for line in result.stderr.splitlines() if line.startswith('[gpu] Vulkan:')), '')
                if not identity or (adapter is not None and adapter != identity):
                    raise RuntimeError('Missing or changed Vulkan adapter identity')
                adapter = identity
                if args.max_regression is not None and "(software device)" in adapter:
                    raise RuntimeError("Software Vulkan cannot qualify a hardware timing gate")
                workload = next((line for line in result.stdout.splitlines() if line.startswith('WORLD_WORKLOAD ')), '')
                if not workload or workloads.setdefault(scene, workload) != workload:
                    raise RuntimeError(f'Missing or changed authored workload for {scene}')
                count_line = next((line for line in result.stdout.splitlines() if line.startswith('WORLD_COUNTS ')), '')
                counts = {k: int(v) for k, v in (part.split('=', 1) for part in count_line.split()[1:])}
                if counts.get('frames') != report['iterations_per_batch']:
                    raise RuntimeError('Missing separate World work counters')
                rows = []
                for line in result.stdout.splitlines():
                    if line.startswith('WORLD_SAMPLE '):
                        parts = line.split()
                        rows.append(dict(host_encode_submit_ms=float(parts[1]), queue_completed_ms=float(parts[2]),
                                         recording_thread_cpu_ms=float(parts[3])))
                if len(rows) != args.samples or not workload or any(
                        any(not math.isfinite(value) or value <= 0 for value in row.values()) or
                        row['host_encode_submit_ms'] > row['queue_completed_ms'] for row in rows):
                    raise RuntimeError('Missing or malformed World timing samples')
                for row in rows:
                    row['completion_fence_wait_ms'] = row['queue_completed_ms'] - row['host_encode_submit_ms']
                frame_count = report['iterations_per_batch']
                frames = frame_rows(result.stdout, frame_count, args.samples) if args.battle_report else []
                durations, vulkan_frames = [], []
                if args.queue_timestamps:
                    timed = stage('vulkan_timing', revision, scene, [str(binaries[revision]), *case], cwd=source,
                                env=env | {'XDG_RUNTIME_DIR': str(runtime),
                                           'XDG_CACHE_HOME': str(source / 'runtime/cache'),
                                           'AT1_VK_QUEUE_TIMING': '1'},
                                log=source / f'{scene}-gpu-{repeat + 1}.log')
                    if identity not in timed.stderr.splitlines() or workload not in timed.stdout.splitlines():
                        raise RuntimeError('GPU run did not use the same adapter and workload')
                    durations = submission_times(timed.stdout, timed.stderr, frame_count)
                    if args.battle_report:
                        vulkan_frames = submission_times(timed.stdout, timed.stderr, frame_count, per_frame=True)
                        if len(vulkan_frames) != len(frames) or not all(v > 0 for v in vulkan_frames):
                            raise RuntimeError('Missing per-frame Vulkan timestamps')
                    # Independent runs: keep CPU and GPU samples in separate series,
                    # not a purported decomposition of the same four frames.
                    if len(durations) != len(rows) or not all(v > 0 for v in durations):
                        raise RuntimeError('Missing GPU timing samples')
                report['measurements'].append(dict(revision=revision, repeat=repeat + 1, scene=scene,
                                                   adapter=identity, workload=workload, counts_per_batch=counts, samples=rows, gpu_submission_ms=durations,
                                                   frames=frames, vulkan_frames_ms=vulkan_frames))
                (out / 'world-comparison.json').write_text(json.dumps(report, indent=2) + '\n')
    def percentile(samples, fraction):
        return sorted(samples)[math.ceil(len(samples)*fraction)-1]

    report['aggregate'] = []
    regressions = []
    for scene in scenes:
        legs = [[leg for leg in report['measurements'] if leg['scene'] == scene and leg['revision'] == rev]
                for rev in revisions]
        for revision, selected in zip(revisions, legs, strict=True):
            samples = [sample for leg in selected for sample in leg['samples']]
            series = {key: [sample[key] for sample in samples] for key in samples[0]}
            if args.queue_timestamps:
                series['gpu_submission_ms'] = [ms for leg in selected for ms in leg['gpu_submission_ms']]
            report['aggregate'].append(dict(revision=revision, scene=scene, samples=len(samples), **{
                key: {f'p{percent}': percentile(values, percent/100) for percent in (50, 95, 99)}
                for key, values in series.items()}))
        if args.max_regression is not None:
            for metric in ('recording_thread_cpu_ms', 'gpu_submission_ms'):
                def gate_series(leg):
                    if args.battle_report:
                        if metric == 'gpu_submission_ms':
                            return leg['vulkan_frames_ms']
                        return [row['recording_cpu_ms'] for row in leg['frames']]
                    return leg['gpu_submission_ms'] if metric == 'gpu_submission_ms' else [
                        row[metric] for row in leg['samples']]
                values = [[percentile(gate_series(leg), .95) for leg in group] for group in legs]
                if regression_legs(*values, ratio=1+args.max_regression, floor_ms=.15):
                    regressions.append(dict(scene=scene, metric=metric, paired_p95_ms=values))
    report['regressions'] = regressions
    report['test_wall_s'] = time.perf_counter()-test_start
    if args.battle_report:
        report['battle_summary'] = summarize_report(report)
        markdown = summary_markdown(report)
        (out / 'battle-summary.md').write_text(markdown)
        print(markdown, end='')
    else:
        print(json.dumps(report['aggregate'], indent=2))
    (out / 'world-comparison.json').write_text(json.dumps(report, indent=2) + '\n')
    if regressions:
        raise SystemExit('Matched battle-effect timing regression: ' + json.dumps(regressions))


if __name__ == '__main__':
    main()
