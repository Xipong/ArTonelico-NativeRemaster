#!/usr/bin/env python3
"""Optional Linux A/B cache-admission evidence; no game, GPU or timing claims."""
import argparse
from datetime import datetime, timezone
import hashlib
import json
import os
from pathlib import Path
import platform
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
SOURCE = 'upstream/runtime/runtime/src/render/gpu/'
FILES = tuple(SOURCE + name for name in (
    'at1_hd_textures.cpp', 'at1_hd_textures.hpp', 'at1_hd_xxhash.h', 'at1_dds.hpp', 'at1_dds_file.hpp',
    'replacement_stream.hpp', 'pcsx2_replacement_key.hpp', 'native_image_binding.hpp', 'native_image_resources.hpp'))
FILES += tuple('native/' + name for name in (
    'at1_resource_identity.hpp', 'at1_resource_selection.hpp',
    'at1_sha256.hpp', 'at1_utf8.hpp'))
FIXTURE = 'tests/native_hd_cache_admission_bench.cpp'
FLAGS = ['-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror', '-pthread']


def digest(data):
    return hashlib.sha256(data).hexdigest()


def git(*args):
    return subprocess.check_output(['git', *args], cwd=ROOT)


def execute(command, output, log, env):
    """Files avoid pipe deadlocks; wait4 reaps this exact child with its RSS."""
    with (output / (log + '.stdout')).open('wb') as stdout, (output / (log + '.stderr')).open('wb') as stderr:
        child = subprocess.Popen(command, cwd=output, stdout=stdout, stderr=stderr, env=env)
        _, status, usage = os.wait4(child.pid, 0)
        child.returncode = os.waitstatus_to_exitcode(status)
    return {'command': command, 'returncode': child.returncode, 'max_rss_kib': usage.ru_maxrss,
            'stdout': log + '.stdout', 'stderr': log + '.stderr'}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--baseline', required=True)
    parser.add_argument('--candidate', required=True)
    parser.add_argument('--output', required=True, type=Path, help='new directory; never overwrite an earlier run')
    parser.add_argument('--repetitions', type=int, default=3)
    args = parser.parse_args()
    if not sys.platform.startswith('linux') or not Path('/proc/self/io').is_file():
        parser.error('Linux /proc/self/io and wait4 are required')
    if not 1 <= args.repetitions <= 100:
        parser.error('--repetitions must be between 1 and 100')
    compiler = shutil.which('g++')
    if not compiler:
        parser.error('g++ is required for both versions')
    refs = {label: git('rev-parse', '--verify', '--end-of-options', ref + '^{commit}').decode().strip()
            for label, ref in (('baseline', args.baseline), ('candidate', args.candidate))}
    output = args.output.expanduser().resolve()
    output.mkdir(parents=True)  # exist_ok=False: failures and earlier evidence stay intact.
    (output / 'build').mkdir(); (output / 'runs').mkdir()
    env = {key: value for key, value in os.environ.items() if not key.startswith('PS2_')}
    fixture = (ROOT / FIXTURE).read_bytes()
    (output / 'fixture.cpp').write_bytes(fixture)
    driver = Path(__file__).read_bytes(); (output / 'driver.py').write_bytes(driver)
    report = {
        'format': 'at1-hd-cache-admission-benchmark-v1', 'status': 'running',
        'timestamp_utc': datetime.now(timezone.utc).isoformat(),
        'scope': 'CPU production Consumer; synthetic sparse 4096x4096 BC3 DDS, 13 mips; no game, GPU, FPS or timing measurements',
        'measurement': {'rss': 'Linux wait4 ru_maxrss, KiB, whole process high-water including setup',
                        'reads': '/proc/self/io rchar delta around one lookup minus before-snapshot read; includes filebuf prefetch, not physical disk I/O',
                        'cache': 'fresh Consumer intake; newly created sparse DDS; no explicit payload prewarm or OS-cache flush',
                        'paths': 'commands and raw log paths are relative to the new output directory'},
        'host': {'platform': platform.platform(), 'compiler': subprocess.check_output([compiler, '--version'], text=True).splitlines()[0],
                 'cpu_affinity': 'inherited affinity; no explicit pinning', 'affinity_cpu_count': len(os.sched_getaffinity(0))},
        'driver': {'path': 'tools/benchmark_hd_cache_admission.py', 'sha256': digest(driver)},
        'fixture': {'path': FIXTURE, 'sha256': digest(fixture)}, 'repetitions': args.repetitions,
        'order': 'per mode and repetition: baseline/candidate on even zero-based rounds, candidate/baseline on odd rounds',
        'versions': {}, 'builds': [], 'runs': [], 'summary': []}
    try:
        for label, commit in refs.items():
            dest = output / 'sources' / label / 'gpu'; dest.mkdir(parents=True)
            hashes = {}
            for name in FILES:
                data = git('show', commit + ':' + name)
                (dest / Path(name).name).write_bytes(data); hashes[name] = digest(data)
            input_header = 'upstream/runtime/runtime/src/render/at1_asset_input.hpp'
            if git('ls-tree', '--name-only', commit, input_header).strip():
                data = git('show', commit + ':' + input_header)
                (dest.parent / Path(input_header).name).write_bytes(data)
                hashes[input_header] = digest(data)
            report['versions'][label] = {'commit': commit, 'requested_ref': getattr(args, label), 'source_sha256': hashes}
            command = [compiler, *FLAGS, '-Isources/' + label + '/gpu', 'fixture.cpp',
                       'sources/' + label + '/gpu/at1_hd_textures.cpp', '-o', 'build/' + label]
            build = execute(command, output, 'build/' + label, env); build['version'] = label
            report['builds'].append(build)
            if build['returncode']:
                raise RuntimeError('compile failed; inspect ' + build['stderr'])
        for repeat in range(args.repetitions):
            order = ('baseline', 'candidate') if repeat % 2 == 0 else ('candidate', 'baseline')
            for mode in ('budget', 'pinned'):
                for label in order:
                    name = f'runs/{len(report["runs"]):02d}-{label}-{mode}'
                    (output / name).mkdir()
                    run = execute(['./build/' + label, mode, name + '/data'], output, name + '/process', env)
                    run.update(version=label, mode=mode, repetition=repeat + 1)
                    report['runs'].append(run)
                    if run['returncode']:
                        raise RuntimeError('fixture failed; inspect ' + run['stderr'])
                    run['metrics'] = json.loads((output / run['stdout']).read_text())
                    if run['metrics']['mode'] != mode:
                        raise RuntimeError('fixture returned an unexpected mode')
        for label in refs:
            for mode in ('budget', 'pinned'):
                runs = [run for run in report['runs'] if run['version'] == label and run['mode'] == mode]
                rss = [run['max_rss_kib'] for run in runs]
                report['summary'].append({'version': label, 'mode': mode,
                                          'read_syscall_bytes': sorted({run['metrics']['read_syscall_bytes'] for run in runs}),
                                          'max_rss_kib_range': [min(rss), max(rss)]})
        report['status'] = 'passed'
    except Exception as error:
        report.update(status='failed', error=str(error))
        raise
    finally:
        (output / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps({'report': str(output / 'report.json'), 'summary': report['summary']}, indent=2))


if __name__ == '__main__':
    main()
