#!/usr/bin/env python3
"""Compare source-owned World rendering from two immutable Git source snapshots.

Each binary uses the same pixel oracle/test harness and -O2 production sources.
Pixel/depth/lifetime checks run before timing. Timed runs have no readback or
capture: values are host encode/submit and queue-completed wall time, not GPU
timestamps, displayed FPS, or a full Viola game benchmark.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import statistics
import subprocess
import tarfile
import io

ROOT = Path(__file__).resolve().parents[1]
RUNNER = Path('tests/rendering/presentation/run_native_motion_prefix_wgpu.py')


def digest(data):
    return hashlib.sha256(data).hexdigest()


def git(*args):
    return subprocess.check_output(['git', *args], cwd=ROOT, timeout=60)


def run(command, *, cwd, env, log, timeout=300):
    result = subprocess.run(command, cwd=cwd, env=env, capture_output=True, text=True, timeout=timeout)
    log.write_text(result.stdout + result.stderr)
    if result.returncode or 'Validation Error' in result.stderr:
        raise RuntimeError(f'{command[0]} failed ({result.returncode}); see {log}\n'
                           + (result.stdout + result.stderr)[-5000:])
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--baseline', required=True, help='baseline Git revision')
    parser.add_argument('--candidate', default='HEAD', help='candidate Git revision')
    parser.add_argument('--sdk', required=True, type=Path, help='matching Linux HAL SDK')
    parser.add_argument('--out', required=True, type=Path, help='new isolated output directory outside Git')
    parser.add_argument('--cxx', default='g++')
    parser.add_argument('--vulkan-icd', default=os.environ.get('VK_ICD_FILENAMES'))
    parser.add_argument('--software-vulkan', action='store_true')
    parser.add_argument('--warmup', type=int, default=1)
    parser.add_argument('--samples', type=int, default=3)
    parser.add_argument('--repeats', type=int, default=2, help='fresh processes; alternate A/B then B/A')
    args = parser.parse_args()
    if not (1 <= args.warmup <= 20 and 1 <= args.samples <= 100 and 1 <= args.repeats <= 10):
        parser.error('warmup 1..20, samples 1..100, repeats 1..10 required')
    revisions = [git('rev-parse', '--verify', '--end-of-options', value + '^{commit}').decode().strip()
                 for value in (args.baseline, args.candidate)]
    if revisions[0] == revisions[1]:
        parser.error('baseline and candidate must differ')
    sdk = args.sdk.resolve(strict=True)
    library = (sdk / 'lib/libat1_vulkan_hal.so').resolve(strict=True)
    out = args.out.resolve()
    if out.is_relative_to(ROOT):
        parser.error('--out must be outside the source checkout')
    out.mkdir(parents=True, exist_ok=False)
    env = {k: v for k, v in os.environ.items() if not k.startswith(('PS2_', 'AT1_', 'WGPU_', 'VK_'))}
    env.update(CXX=args.cxx, AT1_LINUX_VULKAN_ROOT=str(sdk), PS2_GPU_BACKEND='vulkan',
               PS2_GPU_SUBMIT_THREAD='0', PS2_TILE_THREAD='0', PS2_RENDER_PERCENT='100')
    if args.vulkan_icd:
        env['VK_ICD_FILENAMES'] = args.vulkan_icd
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
                  hal_sha256=digest(library.read_bytes()), software_requested=args.software_vulkan,
                  metric='milliseconds per World workload iteration; host wall time, not GPU timestamps',
                  warmup_batches=args.warmup, timed_batches=args.samples, iterations_per_batch=4,
                  compiler=subprocess.check_output([args.cxx, '--version'], text=True),
                  sources={}, pixels=[], measurements=[])
    binaries = {}
    for revision in revisions:
        source = out / revision[:12]
        source.mkdir()
        archive = git('archive', '--format=tar', revision, 'native', 'upstream/runtime')
        report['sources'][revision] = digest(archive)
        with tarfile.open(fileobj=io.BytesIO(archive)) as tar:
            tar.extractall(source, filter='data')
        shutil.copytree(harness, source / 'tests')
        obj = source / 'obj'
        obj.mkdir(mode=0o700)
        build_env = env | {'AGENT_OBJ_DIR': str(obj)}
        run(['python3', str(source / RUNNER), '--optimize', '--pc-material-only', '--build-only'], cwd=source,
            env=build_env, log=source / 'build.log', timeout=600)
        binary = obj / 'native-motion-prefix'
        binaries[revision] = binary
        runtime = source / 'runtime'
        runtime.mkdir(mode=0o700)
        run_env = env | {'XDG_RUNTIME_DIR': str(runtime), 'XDG_CACHE_HOME': str(runtime / 'cache')}
        result = run([str(binary), 'native-pc-materials'], cwd=source, env=run_env,
                     log=source / 'pixels.log')
        if 'PASS PC materials:' not in result.stdout:
            raise RuntimeError(f'Pixel oracle produced no success receipt: {source}')
        report['pixels'].append(dict(revision=revision, binary_sha256=digest(binary.read_bytes()),
                                     receipt=result.stdout.splitlines()))
    adapter = None
    for repeat in range(args.repeats):
        for revision in revisions[::(-1 if repeat % 2 else 1)]:
            source = binaries[revision].parents[1]
            runtime = source / f'timing-{repeat + 1}'
            runtime.mkdir(mode=0o700)
            result = run([str(binaries[revision]), 'native-pc-world-bench', str(args.warmup), str(args.samples)],
                         cwd=source, env=env | {'XDG_RUNTIME_DIR': str(runtime), 'XDG_CACHE_HOME': str(runtime / 'cache')},
                         log=source / f'timing-{repeat + 1}.log')
            identity = next((line for line in result.stderr.splitlines() if '[gpu]' in line and 'on Vulkan' in line), '')
            if not identity or (adapter is not None and adapter != identity):
                raise RuntimeError('Missing or changed Vulkan adapter identity')
            adapter = identity
            workload = next((line for line in result.stdout.splitlines() if line.startswith('WORLD_WORKLOAD ')), '')
            rows = []
            for line in result.stdout.splitlines():
                if line.startswith('WORLD_SAMPLE '):
                    parts = line.split()
                    rows.append(dict(host_encode_submit_ms=float(parts[1]), queue_completed_ms=float(parts[2]),
                                     instrumentation=dict(part.split('=', 1) for part in parts[3:])))
            if len(rows) != args.samples or not workload or any(
                    not 0 < row['host_encode_submit_ms'] <= row['queue_completed_ms'] for row in rows):
                raise RuntimeError('Missing or malformed World timing samples')
            report['measurements'].append(dict(revision=revision, repeat=repeat + 1,
                                               adapter=identity, workload=workload, samples=rows))
            (out / 'world-comparison.json').write_text(json.dumps(report, indent=2) + '\n')
    report['aggregate'] = []
    for revision in revisions:
        samples = [sample for leg in report['measurements'] if leg['revision'] == revision for sample in leg['samples']]
        report['aggregate'].append(dict(revision=revision, samples=len(samples), **{
            key: statistics.median(sample[key] for sample in samples)
            for key in ('host_encode_submit_ms', 'queue_completed_ms')}))
    (out / 'world-comparison.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report['aggregate'], indent=2))


if __name__ == '__main__':
    main()
