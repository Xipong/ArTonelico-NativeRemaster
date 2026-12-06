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
import tarfile
import io

ROOT = Path(__file__).resolve().parents[1]
RUNNER = Path('tests/rendering/presentation/run_native_motion_prefix_vulkan.py')
sys.path.insert(0, str(ROOT / 'tools'))
from build_vulkan import fixture_library_digest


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


def submission_times(stdout, stderr, batch):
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
        result.append(sum(durations[i] for i in range(first, last + 1)) / (batch * 1e6))
    return result


def main():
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
    args = parser.parse_args()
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
                  warmup_batches=args.warmup, timed_batches=args.samples, iterations_per_batch=4,
                  compiler=subprocess.check_output([args.cxx, '--version'], text=True),
                  sources={}, pixels=[], measurements=[])
    binaries = {}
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
        run(['python3', str(source / RUNNER), '--optimize', '--pc-material-only', '--build-only'], cwd=source,
            env=build_env, log=source / 'build.log', timeout=600)
        binary = obj / 'native-motion-prefix'
        binaries[revision] = binary
        runtime = source / 'runtime'
        runtime.mkdir(mode=0o700)
        run_env = env | {'XDG_RUNTIME_DIR': str(runtime), 'XDG_CACHE_HOME': str(runtime / 'cache')}
        image = run([str(binary), 'native-pc-world-pixels', str(args.instances)], cwd=source, env=run_env,
                    log=source / 'dense-pixels.log', timeout=600)
        receipt = next((line for line in image.stdout.splitlines() if line.startswith('WORLD_PIXELS ')), None)
        if not receipt or (report['pixels'] and receipt != report['pixels'][0]['qhd_attachments']):
            raise RuntimeError(f'Dense World color or depth mismatch at {revision}')
        report['pixels'].append(dict(revision=revision, qhd_attachments=receipt, binary_sha256=digest(binary.read_bytes()),
                                     receipt=image.stdout.splitlines()))
    if args.queue_timestamps:
        env['AT1_VK_QUEUE_TIMING'] = '1'
    adapter = None
    for repeat in range(args.repeats):
        for revision in revisions[::(-1 if repeat % 2 else 1)]:
            source = binaries[revision].parents[1]
            runtime = source / f'timing-{repeat + 1}'
            runtime.mkdir(mode=0o700)
            result = run([str(binaries[revision]), 'native-pc-world-bench', str(args.warmup), str(args.samples), str(args.instances)],
                         cwd=source, env=env | {'XDG_RUNTIME_DIR': str(runtime), 'XDG_CACHE_HOME': str(source / 'runtime/cache')},
                         log=source / f'timing-{repeat + 1}.log')
            identity = next((line for line in result.stderr.splitlines() if line.startswith('[gpu] Vulkan:')), '')
            if not identity or (adapter is not None and adapter != identity):
                raise RuntimeError('Missing or changed Vulkan adapter identity')
            adapter = identity
            workload = next((line for line in result.stdout.splitlines() if line.startswith('WORLD_WORKLOAD ')), '')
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
                    not 0 < row['host_encode_submit_ms'] <= row['queue_completed_ms'] for row in rows):
                raise RuntimeError('Missing or malformed World timing samples')
            for row in rows:
                row['completion_fence_wait_ms'] = row['queue_completed_ms'] - row['host_encode_submit_ms']
            if args.queue_timestamps:
                durations = submission_times(result.stdout, result.stderr, report['iterations_per_batch'])
                for row, gpu_ms in zip(rows, durations, strict=True):
                    row['gpu_submission_ms'] = gpu_ms
            report['measurements'].append(dict(revision=revision, repeat=repeat + 1,
                                               adapter=identity, workload=workload, counts_per_batch=counts, samples=rows))
            (out / 'world-comparison.json').write_text(json.dumps(report, indent=2) + '\n')
    report['aggregate'] = []
    for revision in revisions:
        samples = [sample for leg in report['measurements'] if leg['revision'] == revision for sample in leg['samples']]
        report['aggregate'].append(dict(revision=revision, samples=len(samples), **{
            key: {f'p{percent}': sorted(sample[key] for sample in samples)[math.ceil(len(samples)*percent/100)-1]
                  for percent in (50, 95, 99)}
            for key in samples[0]}))
    (out / 'world-comparison.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report['aggregate'], indent=2))


if __name__ == '__main__':
    main()
