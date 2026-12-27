#!/usr/bin/env python3
"""Build/run the native QHD draw component from Git snapshots (WSL driver).

Use isolated AGENT_OBJ_DIR and AGENT_OUT_DIR. Both platforms record the physical
adapter identity. Linux also supports an explicitly requested CPU Vulkan device.
No client, SDL, game data, surface or window.
--compare REF alternates fresh baseline and candidate processes on one adapter.
"""
import argparse
import base64
import hashlib
import json
import math
import os
import re
import shlex
import shutil
import statistics
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from typing import Any

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
from build_vulkan import fixture_library_digest
from windows_toolchain import SDK_ROOT, powershell_command, require_compiler
RUNTIME = Path('upstream/runtime')
GPU = RUNTIME / 'runtime/src/render/gpu'
SOURCE_DIRS = (RUNTIME / 'runtime/src', RUNTIME / 'runtime/include', RUNTIME / 'engine',
               RUNTIME / 'host', Path('native'))
PROGRAM = Path(__file__).with_name('native_qhd_draw_bench.cpp')
SETTINGS = {'PS2_RENDER_PERCENT': '100', 'PS2_TILE_THREAD': '0'}


def read_cmd(*cmd):
    return subprocess.check_output(cmd, cwd=ROOT, timeout=60)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def win(path):
    return read_cmd('wslpath', '-m', str(path)).decode().strip()


def archive(ref):
    return read_cmd('git', 'archive', '--format=tar', ref, *SOURCE_DIRS)


def clean_env():
    return {k: v for k, v in os.environ.items() if not k.upper().startswith(('PS2_', 'AT1_', 'VK_'))}


def ps_quote(value):
    return "'" + str(value).replace("'", "''") + "'"


def build(ref, data, args, sdk, work, bench, boundary):
    work.mkdir()
    bound = work / 'bound'
    bound.mkdir()
    print(f'SOURCE {ref} archive-sha256={sha(data)}', flush=True)

    subprocess.run(['tar', '-xf', '-', '-C', bound], input=data, check=True, timeout=60)
    source = work / PROGRAM.name
    source.write_bytes(bench)
    # Current fixtures use private declarations and ordinary production TUs.
    # A historical comparison snapshot still embeds its original single owner.
    display = bound / GPU / 'display'
    (work / 'native_display_fixture.hpp').write_text(
        (PROGRAM.parent / 'native_display_fixture.hpp').read_text() if display.is_dir()
        else '#include "render/gpu/gpu.cpp"\n')
    bounds = work / 'boundaries.cpp'
    bounds.write_bytes(boundary)
    engine = bound / RUNTIME / 'engine'
    runtime = bound / RUNTIME / 'runtime'
    sources = [source, bounds,
               *(bound / GPU / f'{name}.cpp' for name in ('hwdraw', 'at1_hd_textures', 'authored_painter')),
               *sorted((bound / GPU / 'scene').glob('*.cpp')), *sorted(display.glob('*.cpp')),
               *(engine / f'{name}.cpp' for name in ('vulkan_scene', 'material_pipeline', 'texture_resource_manager',
                                                     'vulkan_effect', 'scene_renderer', 'hse_geometry', 'visual_scene'))]
    windows = args.platform == 'windows'
    path = win if windows else str
    compiler = shlex.split(args.cxx)
    lib = sdk / ('lib/libat1_vulkan.dll.a' if windows else 'lib/libat1_vulkan.so')
    flags = ['-std=c++20', '-DAT1_NATIVE_VULKAN_WITH_RENDERER', '-O2', '-DNDEBUG', '-ffp-contract=off', '-ffunction-sections', '-fdata-sections',
             *['-I' + path(p) for p in (runtime / 'src', runtime / 'include', engine / 'include',
                                       bound / 'native', sdk / 'include')]]
    env = clean_env()
    if windows:
        temp = path(Path(os.environ['TMPDIR']))
        env.update(TEMP=temp, TMP=temp, WSLENV='TEMP:TMP')
    else:
        flags.append('-pthread')
    # Translate paths before spawning the two compilers; the build itself is
    # deliberately small and bounded to the host's two WSL workers.
    jobs = [(src, work / f'{index}-{src.stem}.o') for index, src in enumerate(sources)]
    commands = [(src.name, [*compiler, *flags, '-c', path(src), '-o', path(obj)]) for src, obj in jobs]

    def compile_one(job):
        name, cmd = job
        result = subprocess.run(cmd, cwd=work, env=env, capture_output=True, timeout=220)
        if result.returncode:
            raise RuntimeError(f'compile {name} failed:\n{result.stderr.decode(errors="replace")}')

    with ThreadPoolExecutor(max_workers=2) as pool:
        list(pool.map(compile_one, commands))
    binary = work / ('native-qhd-draw-bench.exe' if windows else 'native-qhd-draw-bench')
    link_flags = ['-luser32', '-lsynchronization'] if windows else ['-pthread', '-Wl,-rpath,' + path(lib.parent)]
    runtime_flags = ['-static-libgcc', '-static-libstdc++'] if windows else []
    subprocess.run([*compiler, *runtime_flags, '-Wl,--gc-sections', *[path(obj) for _, obj in jobs],
                    path(lib), *link_flags, '-o', path(binary)], cwd=work, env=env, timeout=120, check=True)
    if windows:
        shutil.copyfile(lib.parent / 'at1_vulkan.dll', work / 'at1_vulkan.dll')
    return binary


def run(binary, args, workload):
    argv = [workload, str(args.warmup), str(args.samples)]
    env = clean_env()
    runtime = binary.parent / 'runtime'
    runtime.mkdir(mode=0o700, exist_ok=True)
    if args.platform == 'windows':
        # Native env can contain PS2 knobs which WSL cannot see. Clear them
        # locally and avoid direct UNC EXE dispatch; neither needs host edits.
        clear = "Get-ChildItem Env: | Where-Object { $_.Name -match '^(PS2_|AT1_|VK_)' } | Remove-Item"
        local = SETTINGS | {'TEMP': win(runtime), 'TMP': win(runtime)}
        script = '; '.join(["$ErrorActionPreference='Stop'", clear, *[f'$env:{k}={ps_quote(v)}' for k, v in local.items()],
                            'Set-Location -LiteralPath ' + ps_quote(win(binary.parent)),
                            '& ' + ' '.join(map(ps_quote, [win(binary), *argv])), 'exit $LASTEXITCODE'])
        command = [args.powershell, '-NoLogo', '-NoProfile', '-NonInteractive', '-EncodedCommand',
                   base64.b64encode(script.encode('utf-16le')).decode()]
    else:
        env.update(SETTINGS, XDG_RUNTIME_DIR=str(runtime), XDG_CACHE_HOME=str(runtime / 'cache'))
        if args.software_vulkan:
            env['AT1_TEST_SOFTWARE_ADAPTER'] = '1'
        if args.vulkan_icd:
            env['VK_DRIVER_FILES'] = args.vulkan_icd
        command = [binary, *argv]
    # A software adapter rasterizes eight full QHD frames in each batch.
    # Allow for startup and the two additional frames used for pixel checks.
    seconds_per_batch = 120 if args.software_vulkan else 10
    deadline = max(180, 60 + seconds_per_batch * (args.warmup + args.samples))
    res = subprocess.run(command, cwd=runtime, env=env, capture_output=True, timeout=deadline)
    stdout = res.stdout.decode(errors='replace')
    stderr = res.stderr.decode(errors='replace')
    if res.returncode or 'Validation Error' in stderr:
        raise RuntimeError(f'benchmark ({res.returncode}):\n{stdout}\n{stderr}')
    adapter, texture = [next(line for line in stdout.splitlines() if line.startswith(prefix))
                        for prefix in ('ADAPTER ', 'TEXTURE ')]
    settings_proof = [line for line in stderr.splitlines()
                      if 'shader route:' in line or 'shader compiler:' in line]
    texture_hashes = re.findall(r'hash[07]=([0-9a-f]{16})', texture)
    rows = [list(map(float, line.split()[1:])) for line in stdout.splitlines() if line.startswith('SAMPLE ')]
    startup = [list(map(float, line.split()[1:])) for line in stdout.splitlines() if line.startswith('STARTUP ')]
    if len(startup) != 1 or len(startup[0]) != 3 or any(not math.isfinite(x) or x < 0 for x in startup[0]) or not 0 < startup[0][0] <= startup[0][2]:
        raise RuntimeError(f'invalid component startup output:\n{stdout}\n{stderr}')
    if len(texture_hashes) != 2 or len(rows) != args.samples or any(
            len(row) != 3 or not all(math.isfinite(x) for x in row) or not 0 < row[0] <= row[1] or row[2] < 0
            for row in rows):
        raise RuntimeError(f'invalid benchmark output:\n{stdout}\n{stderr}')
    return {'adapter': adapter, 'compiler_route': settings_proof, 'texture': texture, 'hashes': texture_hashes,
            'startup_ms': dict(zip(('gpu_init_wall', 'gpu_init_thread_cpu', 'first_completed_frame_wall'), startup[0])),
            'batch_ms': rows}


def metrics(rows):
    # Each observation is the per-frame mean of one eight-frame batch.
    result = {}
    for name, column in zip(('host_encode_submit_ms', 'queue_completed_ms', 'record_thread_cpu_ms'), zip(*rows)):
        values = sorted(value / 8 for value in column)
        result[name] = statistics.median(values)
        for percentile in (95, 99):
            result[f'{name}_p{percentile}'] = values[math.ceil(len(values) * percentile / 100) - 1]
    return result


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--ref', default='HEAD', help='native renderer Git revision (default: HEAD)')
    p.add_argument('--compare', metavar='REF', help='alternate --ref and this native candidate revision')

    p.add_argument('--platform', choices=('windows', 'linux'), default='windows')
    p.add_argument('--sdk', type=Path, help='Vulkan SDK (or AT1_VULKAN_ROOT / AT1_LINUX_VULKAN_ROOT)')
    p.add_argument('--compare-sdk', type=Path, help='candidate Vulkan SDK for --compare')
    p.add_argument('--cxx', help='compiler command (or AT1_WINDOWS_CXX / CXX)')
    p.add_argument('--software-vulkan', action='store_true', help='explicit Linux software adapter run')
    p.add_argument('--vulkan-icd', default=os.environ.get('VK_DRIVER_FILES') or os.environ.get('VK_ICD_FILENAMES'), help='explicit Vulkan driver manifest')
    p.add_argument('--warmup', type=int, default=8, help='untimed 8-iteration batches in each process')
    p.add_argument('--samples', type=int, default=20, help='timed 8-iteration batches in each process')
    p.add_argument('--repeats', type=int, default=3, help='fresh processes per workload/ref; A/B then B/A')

    args = p.parse_args()
    windows = args.platform == 'windows'
    if args.software_vulkan and windows:
        p.error('--software-vulkan is Linux-only')
    if not (1 <= args.warmup <= 4096 and 1 <= args.samples <= 4096 and 1 <= args.repeats <= 20):
        p.error('warmup/samples must be 1..4096 and repeats 1..20')
    if 'AGENT_OBJ_DIR' not in os.environ or 'AGENT_OUT_DIR' not in os.environ:
        p.error('set AGENT_OBJ_DIR and AGENT_OUT_DIR to isolated work directories')
    sdk_variable = 'AT1_VULKAN_ROOT' if windows else 'AT1_LINUX_VULKAN_ROOT'
    args.sdk = Path(args.sdk or os.environ.get(sdk_variable) or SDK_ROOT / 'ps2-native-deps' /
                    ('windows-x64/at1-vulkan' if windows else 'linux-x64/at1-vulkan')).expanduser().resolve()
    if not args.sdk.is_dir():
        p.error(f'Vulkan SDK is unavailable; supply --sdk, {sdk_variable} or AT1_SDK_ROOT')
    try:
        if not args.cxx:
            args.cxx = shlex.quote(str(require_compiler())) if windows else os.environ.get('CXX') or 'g++'
        if windows:
            args.powershell = powershell_command()
    except RuntimeError as error:
        p.error(str(error))

    resolve = lambda s: read_cmd('git', 'rev-parse', '--verify', '--end-of-options', s + '^{commit}').decode().strip()
    revisions = ([resolve(args.ref), resolve(args.compare)] if args.compare else [resolve(args.ref)])
    if len(revisions) != len(set(revisions)):
        p.error('candidate is identical to the baseline revision')
    if args.compare_sdk and not args.compare:
        p.error('--compare-sdk requires --compare')
    sdks = {ref: args.sdk for ref in revisions}
    if args.compare_sdk:
        sdks[revisions[1]] = args.compare_sdk.resolve(strict=True)
    libraries = {}
    for ref, sdk in sdks.items():
        receipt = json.loads((sdk / 'build-receipt.json').read_text())
        sources = receipt['sources']
        libraries[ref] = fixture_library_digest(sdk, 'at1_vulkan.dll' if windows else 'libat1_vulkan.so', receipt)
        actual = read_cmd('git', 'ls-tree', '-r', '--name-only', ref, 'upstream/runtime/engine/vulkan').decode().splitlines()
        if set(actual) != set(sources) or any(sha(read_cmd('git', 'show', f'{ref}:{name}')) != sources[name] for name in actual):
            p.error(f'SDK at {sdk} does not match Vulkan sources at {ref}')
    archives = {ref: archive(ref) for ref in revisions}

    bench = PROGRAM.read_bytes()
    boundary = (ROOT / 'tests/native_vulkan_boundaries.cpp').read_bytes()
    report: dict[str, Any] = dict(revisions=revisions, platform=args.platform, backend='vulkan', settings=SETTINGS,
                  software_requested=args.software_vulkan, warmup_batches=args.warmup, timed_batches=args.samples,
                  benchmark_sha256=sha(bench), runner_sha256=sha(Path(__file__).read_bytes()),
                  boundary_sha256=sha(boundary), source_archives_sha256={ref: sha(data) for ref, data in archives.items()},
                  compiler=read_cmd(*shlex.split(args.cxx), '--version').decode(),
                  vulkan_sha256=libraries,
                  measurements=[])
    binaries = {ref: build(ref, archives[ref], args, sdks[ref], Path(os.environ['AGENT_OBJ_DIR']) / ref[:12], bench, boundary)
                for ref in revisions}
    # Compare physical adapter/driver identity and output hashes, not the
    # compiler route: a shader migration intentionally changes that route.
    report['component_binary_bytes'] = {ref: path.stat().st_size for ref, path in binaries.items()}
    report['renderer_library_bytes'] = {ref: (sdk / ('lib/at1_vulkan.dll' if windows else 'lib/libat1_vulkan.so')).stat().st_size for ref, sdk in sdks.items()}
    report['scope'] = 'headless synthetic component, fixture SDK; not full PLAYER startup/size or isolated GPU timestamp timings'
    report['driver_cache'] = 'ambient driver cache; each leg is a fresh process, not a proven cold driver cache'
    adapter = None
    for workload in ('resident', 'stream'):
        expected = None
        for i in range(args.repeats):
            for ref in revisions[::(-1 if i % 2 else 1)]:
                leg = run(binaries[ref], args, workload)
                identity = leg['adapter']
                adapter = adapter or identity
                expected = expected or leg['hashes']
                if identity != adapter or leg['hashes'] != expected:
                    raise RuntimeError(f'adapter/texture diverged for {ref}: {leg}; expected {adapter}, {expected}')
                leg.update(revision=ref, workload=workload, repeat=i + 1, **metrics(leg['batch_ms']))
                report['measurements'].append(leg)
                print(json.dumps({k: v for k, v in leg.items() if k != 'batch_ms'}), flush=True)
    report['startup_aggregate_ms'] = [dict(revision=ref, workload=workload, **{
        key: statistics.median(leg['startup_ms'][key] for leg in report['measurements']
                               if (leg['revision'], leg['workload']) == (ref, workload))
        for key in ('gpu_init_wall', 'gpu_init_thread_cpu', 'first_completed_frame_wall')})
        for workload in ('resident', 'stream') for ref in revisions]
    report['aggregate'] = [dict(revision=ref, workload=workload,
                                **metrics([row for leg in report['measurements']
                                           if (leg['revision'], leg['workload']) == (ref, workload)
                                           for row in leg['batch_ms']]))
                           for workload in ('resident', 'stream') for ref in revisions]
    out = Path(os.environ['AGENT_OUT_DIR']) / 'native-qhd-draw.json'
    out.write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report['aggregate']), flush=True)


if __name__ == '__main__':
    main()
