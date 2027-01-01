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
RUNTIME = 'upstream/runtime/'
CORE = RUNTIME + 'core'
GPU = 'runtime/src/render/gpu/'
FILES = tuple(RUNTIME + GPU + name for name in (
    'at1_hd_textures.cpp', 'at1_hd_textures.hpp', 'native_image_binding.hpp', 'native_image_resources.hpp'))
FILES += tuple('native/' + name for name in (
    'at1_resource_identity.hpp', 'at1_resource_selection.hpp', 'at1_image_data.hpp'))
FILES += (RUNTIME + 'runtime/include/at1_published_lease.hpp', RUNTIME + 'runtime/include/at1_image_source.hpp')
SHARED = tuple(GPU + name for name in (
    'at1_hd_xxhash.h', 'at1_dds.hpp', 'at1_dds_file.hpp', 'replacement_stream.hpp', 'pcsx2_replacement_key.hpp',
    'replacement_intake.hpp', 'replacement_residency.hpp', 'texture_region.hpp',
    'replacement_name.hpp', 'replacement_worker.hpp', 'replacement_digest.hpp', 'native_image_binding.hpp', 'native_image_resources.hpp'))
SHARED += ('runtime/include/ps2/gs_image_transfer.hpp', 'runtime/include/ps2/utf8.hpp', 'runtime/include/ps2/gs_types.hpp', 'runtime/include/ps2/published_lease.hpp',
           'runtime/include/at1_image_data.hpp', 'runtime/include/ps2/image_source.hpp',
           'runtime/include/at1_sha256.hpp', 'runtime/include/ps2/ram_address.hpp', 'runtime/src/render/at1_asset_input.hpp')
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
            dest = Path('sources') / label
            hashes = {}
            # Read each revision's gitlink directly. An older baseline may
            # still have these files in the adapter repository itself.
            link = git('ls-tree', commit, CORE).decode().split()
            pin = link[2] if link and link[0] == '160000' else None
            def stage(name, data):
                path = output / dest / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(data)
                hashes[name] = digest(data)
            for name in FILES:
                if git('ls-tree', '--name-only', commit, name).strip():
                    stage(name, git('show', commit + ':' + name))
            for name in SHARED:
                if pin and git('-C', CORE, 'ls-tree', '--name-only', pin, name).strip():
                    stage(CORE + '/' + name, git('-C', CORE, 'show', pin + ':' + name))
                else:
                    # Historical A/B inputs used the native include directory for this header.
                    previous = 'native/' + Path(name).name if name == 'runtime/include/at1_sha256.hpp' else RUNTIME + name
                    if git('ls-tree', '--name-only', commit, previous).strip():
                        stage(previous, git('show', commit + ':' + previous))
            report['versions'][label] = {'commit': commit, 'core_commit': pin,
                                         'requested_ref': getattr(args, label), 'source_sha256': hashes}
            includes = ('native', RUNTIME + GPU, RUNTIME + 'runtime/include',
                        CORE + '/' + GPU, CORE + '/runtime/include')
            command = [compiler, *FLAGS, *('-I' + str(dest / name) for name in includes), 'fixture.cpp',
                       str(dest / (RUNTIME + GPU + 'at1_hd_textures.cpp')), '-o', 'build/' + label]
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
