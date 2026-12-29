#!/usr/bin/env python3
"""Build World recording and queue workloads from the selected source tree.

Every supporting translation unit is built for this invocation. --objects is
the parent of a new persistent object directory, not a cache from another
fixture. AT1_LINUX_VULKAN_ROOT identifies the matching Vulkan fixture SDK.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys
from tempfile import mkdtemp
from time import perf_counter

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tests'))
from native_fixture_build import compile_objects, core_includes
from native_renderer_sources import painter_boundary, painter_support_sources


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def stage_fixture(root, fixture_root, directory):
    if root == fixture_root:
        return fixture_root
    # Fixtures include production headers relative to tests/ as well as via
    # -I. Keep their unmodified source together, but resolve every such path
    # against the selected production tree instead of the fixture checkout.
    staged = directory / 'fixture'
    staged.mkdir()
    shutil.copytree(fixture_root / 'tests', staged / 'tests',
                    ignore=shutil.ignore_patterns('__pycache__', '.pytest_cache', '*.pyc'))
    for name in ('native', 'upstream', 'tools', 'third_party', 'config'):
        (staged / name).symlink_to(root / name, target_is_directory=True)
    return staged


def build_benchmark(root, fixture_root, objects, output, compiler, headers, library, jobs, workload='field', *, timing=None):
    started = perf_counter()
    objects.mkdir(parents=True, exist_ok=True)
    output.mkdir(parents=True, exist_ok=True)
    directory = Path(mkdtemp(prefix='recording-bench-', dir=objects))
    if workload != 'observation':
        fixture_root = stage_fixture(root, fixture_root, directory)
    runtime = root / 'upstream/runtime/runtime'
    gpu = runtime / 'src/render/gpu'
    engine = root / 'upstream/runtime/engine'
    fixture = fixture_root / 'tests/rendering/presentation/native_motion_prefix_vulkan.cpp'
    if workload == 'observation':
        source = ROOT / 'tests/rendering/presentation/visual_observation_bench.cpp'
    elif workload == 'dense':
        source = fixture
    else:
        source_name = {'field': 'native_pc_recording_bench.cpp', 'rigid': 'native_rigid_recording_bench.cpp',
                       'prepared-vertices': 'native_prepared_vertex_residency.cpp',
                       'publication-backlog': 'native_publication_backlog_bench.cpp'}[workload]
        source = fixture_root / 'tests/rendering/materials' / source_name
    boundary = painter_boundary(fixture_root, directory)
    sources = [source, *painter_support_sources(root, fixture, boundary)]
    flags = ['-std=c++20', '-O2', '-UNDEBUG', '-ffp-contract=off',
             '-ffunction-sections', '-fdata-sections', '-pthread',
             '-DAT1_BENCH_FIXTURE="' + str(fixture) + '"',
             *['-I' + str(p) for p in (directory, gpu, runtime / 'src', runtime / 'include',
                                     root / 'native', fixture_root / 'tests', engine / 'include', headers, *core_includes(root))]]
    if workload == 'dense':
        flags.append('-DAT1_NATIVE_PC_ONLY')
    if timing:
        timing('stage-and-inventory', perf_counter() - started)
    started = perf_counter()
    compiled = compile_objects(sources, compiler, flags, directory, jobs=jobs,
                               compile_timeout=300, dependencies=True,
                               **({'timing': timing} if timing else {}))
    if timing:
        timing('compile-total', perf_counter() - started)
    started = perf_counter()
    # The fixture owns its call observers. Derive link wrapping from its actual
    # object so its observer set stays exact for the selected source revision.
    undefined = subprocess.check_output(['nm', '-u', compiled[0]], text=True)
    observers = sorted(set(re.findall(r'\b__real_(at1Vk\w+)\b', undefined)))
    if timing:
        timing('resolve-observers', perf_counter() - started)
    binary = output / 'recording-bench'
    started = perf_counter()
    subprocess.run([*compiler, *compiled, '-Wl,--gc-sections',
                    *['-Wl,--wrap=' + name for name in observers], '-pthread', library,
                    '-Wl,-rpath,' + str(library.parent), '-o', binary], check=True, timeout=90)
    if timing:
        timing('link', perf_counter() - started)
    started = perf_counter()
    rows = []
    for source, obj in zip(sources, compiled):
        depfile = obj.with_suffix('.d').read_text().replace('\\\n', '')
        dependencies = sorted({Path(name).resolve(strict=True)
                               for name in shlex.split(depfile.partition(':')[2])})
        rows.append(dict(source=str(source), source_sha256=sha(source), object=str(obj), object_sha256=sha(obj),
                         dependencies={str(path): sha(path) for path in dependencies}))
    if timing:
        timing('dependency-receipt', perf_counter() - started)
    return binary, flags, observers, rows


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source-root', type=Path, default=ROOT, help='production sources used for this binary')
    parser.add_argument('--fixture-root', type=Path, default=ROOT, help='checkout providing shared benchmark inputs and observers')
    parser.add_argument('--objects', type=Path, required=True, help='parent directory for this build\'s persistent objects')
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--compiler', default=os.environ.get('CXX', 'clang++'))
    parser.add_argument('--build-jobs', type=int, choices=range(1, 5), default=2)
    parser.add_argument('--build-timings', action='store_true', help='report build phase and per-TU elapsed times')
    parser.add_argument('--workload', choices=('field', 'rigid', 'dense', 'prepared-vertices', 'publication-backlog'), default='field',
                        help='retained Field, rigid or dense World timing, or prepared vertex ownership oracle')
    args = parser.parse_args()
    def report_timing(phase, elapsed):
        print(f'RECORDING_BUILD_TIMING {phase} {elapsed:.3f}s', flush=True)

    timing = report_timing if args.build_timings else None
    started = perf_counter()
    root = args.source_root.resolve(strict=True)
    fixture_root = args.fixture_root.resolve(strict=True)
    sdk = Path(os.environ['AT1_LINUX_VULKAN_ROOT']).resolve(strict=True)
    library = (sdk / 'lib/libat1_vulkan.so').resolve(strict=True)
    # Refuse a mismatched SDK before spending time compiling production owners.
    receipt = json.loads((sdk / 'build-receipt.json').read_text())
    shader_root = root / 'upstream/runtime/core/engine/vulkan'
    crate_sources = {p.relative_to(root).as_posix(): sha(p)
                     for p in sorted(shader_root.rglob('*')) if p.is_file()
                     and 'target' not in p.relative_to(root).parts}
    if receipt['sources'] != crate_sources or receipt['fixture_libraries'].get(library.name) != sha(library):
        raise ValueError(f'{library} does not match the selected shader checkout {root}')
    if timing:
        timing('verify-sdk-receipt', perf_counter() - started)
    compiler = shlex.split(args.compiler)
    output = args.output.resolve()
    binary, flags, observers, compiled = build_benchmark(
        root, fixture_root, args.objects.resolve(), output, compiler, sdk / 'include', library, args.build_jobs, args.workload,
        timing=timing)
    started = perf_counter()
    revision = subprocess.run(['git', 'rev-parse', 'HEAD'], cwd=root, text=True, capture_output=True)
    manifest = dict(head=revision.stdout.strip() if revision.returncode == 0 else None,
                    source_root=str(root), fixture_root=str(fixture_root),
                    binary_sha256=sha(binary), library_sha256=sha(library),
                    sdk_receipt_sha256=sha(sdk / 'build-receipt.json'),
                    compiler=subprocess.check_output([*compiler, '--version'], text=True),
                    compiled=compiled, shader_sources=crate_sources, native_observers=observers, flags=flags)
    (output / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
    if timing:
        timing('manifest', perf_counter() - started)
    print(binary, flush=True)


if __name__ == '__main__':
    main()
