#!/usr/bin/env python3
"""Build/run the native QHD draw component from Git snapshots (WSL driver).

Run via agent-storage. Default Windows/Vulkan refuses all hardware besides
RX 6800 XT. --platform linux --backend vulkan is an explicit, noncomparable
fallback (may use software). No client, SDL, game data, surface or window.
--compare REF alternates fresh baseline and candidate processes on one adapter.
"""
import argparse
import base64
import hashlib
import json
import os
import re
import shlex
import shutil
import statistics
import subprocess
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from typing import Any

ROOT = Path(__file__).resolve().parents[1]
TOOLS = ROOT.parents[1] / 'toolchains'
BASELINE = '87b6d2523f80c512e8f6bc0571a51e67eb7b79c9'
RUNTIME = Path('upstream/runtime')
GPU = RUNTIME / 'runtime/src/gs/gpu'
SOURCE_DIRS = (RUNTIME / 'runtime/src', RUNTIME / 'runtime/include', RUNTIME / 'engine',
               RUNTIME / 'host', Path('native'))
SHADERS = {'kSourceMemoryShader': 'source_memory.wgsl', 'kHwShader': 'hwdraw.wgsl',
           'kBlitShader': 'blit.wgsl', 'kWindowUiShader': 'window_ui.wgsl'}
PROGRAM = Path(__file__).with_name('native_qhd_draw_bench.cpp')
PS = '/mnt/c/Windows/System32/WindowsPowerShell/v1.0/powershell.exe'
SETTINGS = {'PS2_RENDER_PERCENT': '100', 'PS2_GPU_SUBMIT_THREAD': '0', 'PS2_TILE_THREAD': '0'}


def read_cmd(*cmd):
    return subprocess.check_output(cmd, cwd=ROOT, timeout=60)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def win(path):
    return read_cmd('wslpath', '-m', str(path)).decode().strip()


def archive(ref):
    return read_cmd('git', 'archive', '--format=tar', ref, *SOURCE_DIRS)


def clean_env():
    return {k: v for k, v in os.environ.items() if not k.upper().startswith(('PS2_', 'AT1_', 'WGPU_', 'VK_'))}


def ps_quote(value):
    return "'" + str(value).replace("'", "''") + "'"


def gs_tables(gs):
    # Same renderer-only projection as run_pc_scene_wgpu.painter_sources:
    # MinGW retains exported GS entrypoints if the whole scheduler TU is linked.
    def function(signature):
        start = gs.index(signature)
        return gs[start:gs.index('\n}', start) + 2] + '\n'

    return ('#include "gs/gs.hpp"\n#include <algorithm>\n#include <cstring>\nnamespace ps2::gs {\n'
            'alignas(64) std::uint8_t g_memory[kMemorySize];\nstd::uint32_t g_setup_generation = 0;\n'
            + gs[gs.index('std::uint32_t g_off32['):gs.index('void raise(std::uint32_t bit)')]
            + ''.join(function(name) for name in ('std::uint32_t bits_per_pixel(', 'void swizzle_tables(',
                                                   'std::uint32_t address32(', 'void mip_levels('))
            + 'void fixture_build_tables() { build_tables(); }\n}\n')


def build(ref, data, args, work, bench, boundary):
    work.mkdir()
    bound = work / 'bound'
    bound.mkdir()
    print(f'SOURCE {ref} archive-sha256={sha(data)}', flush=True)

    subprocess.run(['tar', '-xf', '-', '-C', bound], input=data, check=True, timeout=60)
    source = work / PROGRAM.name
    source.write_bytes(bench)
    bounds = work / 'boundaries.cpp'
    bounds.write_bytes(boundary)
    shader = work / 'shaders.cpp'
    shader.write_bytes(b'\n'.join(f'extern const char {sym}[]=R"AT1('.encode() + (bound / GPU / name).read_bytes()
                                 + b')AT1";' for sym, name in SHADERS.items()))
    memory = work / 'memory.cpp'
    memory.write_text(gs_tables((bound / RUNTIME / 'runtime/src/gs/gs.cpp').read_text()))
    engine = bound / RUNTIME / 'engine'
    runtime = bound / RUNTIME / 'runtime'
    sources = [source, bounds, shader, memory,
               *(bound / GPU / f'{name}.cpp' for name in ('hwdraw', 'hwstat', 'at1_hd_textures', 'authored_painter')),
               *(engine / f'{name}.cpp' for name in ('wgpu_scene', 'material_pipeline', 'texture_resource_manager',
                                                     'wgpu_effect', 'scene_renderer', 'hse_geometry'))]
    windows = args.platform == 'windows'
    path = win if windows else str
    sdk = args.sdk
    compiler = shlex.split(args.cxx)
    lib = sdk / ('lib/libwgpu_native.dll.a' if windows else 'lib/libwgpu_native.so')
    flags = ['-std=c++20', '-DPS2_GPU', '-O2', '-DNDEBUG', '-ffp-contract=off', '-ffunction-sections', '-fdata-sections',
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
    jobs = [(src, work / (src.stem + '.o')) for src in sources]
    commands = [(src.name, [*compiler, *flags, '-c', path(src), '-o', path(obj)]) for src, obj in jobs]

    def compile_one(job):
        name, cmd = job
        result = subprocess.run(cmd, cwd=work, env=env, capture_output=True, timeout=220)
        if result.returncode:
            raise RuntimeError(f'compile {name} failed:\n{result.stderr.decode(errors="replace")}')

    with ThreadPoolExecutor(max_workers=min(2, int(os.environ.get('CMAKE_BUILD_PARALLEL_LEVEL') or 2))) as pool:
        list(pool.map(compile_one, commands))
    binary = work / ('native-qhd-draw-bench.exe' if windows else 'native-qhd-draw-bench')
    link_flags = ['-luser32', '-lsynchronization'] if windows else ['-pthread', '-Wl,-rpath,' + path(lib.parent)]
    runtime_flags = ['-static-libgcc', '-static-libstdc++'] if windows else []
    subprocess.run([*compiler, *runtime_flags, '-Wl,--gc-sections', *[path(obj) for _, obj in jobs],
                    path(lib), *link_flags, '-o', path(binary)], cwd=work, env=env, timeout=120, check=True)
    if windows:
        shutil.copyfile(lib.parent / 'wgpu_native.dll', work / 'wgpu_native.dll')
    return binary


def run(binary, args, workload):
    settings = SETTINGS | {'PS2_GPU_BACKEND': args.backend}
    argv = [args.backend, workload, str(args.warmup), str(args.samples)]
    env = clean_env()
    runtime = binary.parent / 'runtime'
    runtime.mkdir(mode=0o700, exist_ok=True)
    if args.platform == 'windows':
        # Native env can contain PS2 knobs which WSL cannot see. Clear them
        # locally and avoid direct UNC EXE dispatch; neither needs host edits.
        clear = "Get-ChildItem Env: | Where-Object { $_.Name -match '^(PS2_|AT1_|WGPU_|VK_)' } | Remove-Item"
        local = settings | {'TEMP': win(runtime), 'TMP': win(runtime)}
        script = '; '.join(["$ErrorActionPreference='Stop'", clear, *[f'$env:{k}={ps_quote(v)}' for k, v in local.items()],
                            'Set-Location -LiteralPath ' + ps_quote(win(binary.parent)),
                            '& ' + ' '.join(map(ps_quote, [win(binary), *argv])), 'exit $LASTEXITCODE'])
        command = [PS, '-NoLogo', '-NoProfile', '-NonInteractive', '-EncodedCommand',
                   base64.b64encode(script.encode('utf-16le')).decode()]
    else:
        env.update(settings, XDG_RUNTIME_DIR=str(runtime), XDG_CACHE_HOME=str(runtime / 'cache'))
        if args.software_vulkan:
            env['PS2_GPU_FALLBACK'] = '1'
        command = [binary, *argv]
    res = subprocess.run(command, cwd=runtime, env=env, capture_output=True, timeout=180)
    stdout = res.stdout.decode(errors='replace')
    stderr = res.stderr.decode(errors='replace')
    if res.returncode or 'Validation Error' in stderr:
        raise RuntimeError(f'benchmark ({res.returncode}):\n{stdout}\n{stderr}')
    adapter, texture = [next(line for line in stdout.splitlines() if line.startswith(prefix))
                        for prefix in ('ADAPTER ', 'TEXTURE ')]
    settings_proof = [line for line in stderr.splitlines() if 'shader compiler:' in line]
    texture_hashes = re.findall(r'hash[07]=([0-9a-f]{16})', texture)
    rows = [list(map(float, line.split()[1:])) for line in stdout.splitlines() if line.startswith('SAMPLE ')]
    if len(texture_hashes) != 2 or len(rows) != args.samples or any(not 0 < a <= b for a, b in rows):
        raise RuntimeError(f'invalid benchmark output:\n{stdout}\n{stderr}')
    return {'adapter': adapter, 'compiler_route': settings_proof, 'texture': texture, 'hashes': texture_hashes,
            'batch_ms': rows}


def metrics(rows):
    # Batch end is checked by a queue completion callback; neither metric is
    # a pure GPU timestamp. Median across batches, per workload iteration.
    return dict(zip(('host_encode_submit_ms', 'queue_completed_ms'),
                    [statistics.median(column) / 8 for column in zip(*rows)]))


def main():
    p = argparse.ArgumentParser(description=__doc__)
    group = p.add_mutually_exclusive_group()
    group.add_argument('--ref', default=BASELINE, help='one Git revision (default: #78)')
    group.add_argument('--compare', metavar='REF', help='alternate #78 and this candidate Git revision')

    p.add_argument('--platform', choices=('windows', 'linux'), default='windows')
    p.add_argument('--backend', choices=('vulkan', 'dx12'), default='vulkan')
    p.add_argument('--sdk', type=Path)
    p.add_argument('--cxx')
    p.add_argument('--software-vulkan', action='store_true', help='explicit Linux software fallback, not Windows evidence')
    p.add_argument('--warmup', type=int, default=8, help='untimed 8-iteration batches in each process')
    p.add_argument('--samples', type=int, default=20, help='timed 8-iteration batches in each process')
    p.add_argument('--repeats', type=int, default=3, help='fresh processes per workload/ref; A/B then B/A')

    args = p.parse_args()
    windows = args.platform == 'windows'
    if (args.backend == 'dx12' and not windows) or (args.software_vulkan and windows):
        p.error('DX12 is Windows-only; --software-vulkan is Linux-only')
    if not (1 <= args.warmup <= 4096 and 1 <= args.samples <= 4096 and 1 <= args.repeats <= 20):
        p.error('warmup/samples must be 1..4096 and repeats 1..20')
    if 'AGENT_OBJ_DIR' not in os.environ or 'AGENT_OUT_DIR' not in os.environ:
        p.error('run under agent-storage')
    args.sdk = (args.sdk or TOOLS / 'ps2-native-deps' / ('windows-x64/wgpu-native' if windows else
                                                       'linux-x64/wgpu-native-v29.0.1.1')).resolve(strict=True)
    args.cxx = args.cxx or (str(TOOLS / 'llvm-mingw/llvm-mingw-20260616-ucrt-x86_64/bin/clang++.exe')
                            if windows else 'clang++')

    resolve = lambda s: read_cmd('git', 'rev-parse', '--verify', '--end-of-options', s + '^{commit}').decode().strip()
    revisions = ([BASELINE, resolve(args.compare)] if args.compare else [resolve(args.ref)])
    if len(revisions) != len(set(revisions)):
        p.error('candidate is identical to the baseline revision')
    archives = {ref: archive(ref) for ref in revisions}

    bench = PROGRAM.read_bytes()
    # Snapshot only unrelated host boundaries from #78. Do not import the
    # mutable pytest harness or freeze any production C++/WGSL for candidate.
    boundary = read_cmd('git', 'show', f'{BASELINE}:tests/tim1_gs_gpu_boundaries.cpp')
    boundary = boundary.split(b'// Experimental hardware raster route')[0]
    assert boundary.count(b'frame_count(){return 0;}') == 1
    boundary = (b'#include <cstdint>\nextern std::uint64_t benchmark_source_id;\n' +
                boundary.replace(b'frame_count(){return 0;}', b'frame_count(){return benchmark_source_id;}') +
                b'\nnamespace ps2 { unsigned video_options(){return 0;} namespace hitch { double thread_cpu_ms(){return 0;} } }\n')
    report: dict[str, Any] = dict(revisions=revisions, platform=args.platform, backend=args.backend, settings=SETTINGS,
                  software_requested=args.software_vulkan, warmup_batches=args.warmup, timed_batches=args.samples,
                  benchmark_sha256=sha(bench), runner_sha256=sha(Path(__file__).read_bytes()),
                  boundary_sha256=sha(boundary), source_archives_sha256={ref: sha(data) for ref, data in archives.items()},
                  compiler=read_cmd(*shlex.split(args.cxx), '--version').decode(),
                  wgpu_sha256=sha((args.sdk / ('lib/wgpu_native.dll' if windows else 'lib/libwgpu_native.so')).read_bytes()),
                  measurements=[])
    binaries = {ref: build(ref, archives[ref], args, Path(os.environ['AGENT_OBJ_DIR']) / ref[:12], bench, boundary)
                for ref in revisions}
    adapter = None
    for workload in ('resident', 'stream'):
        expected = None
        for i in range(args.repeats):
            for ref in revisions[::(-1 if i % 2 else 1)]:
                leg = run(binaries[ref], args, workload)
                identity = (leg['adapter'], leg['compiler_route'])
                adapter = adapter or identity
                expected = expected or leg['hashes']
                if identity != adapter or leg['hashes'] != expected:
                    raise RuntimeError(f'adapter/texture diverged for {ref}: {leg}; expected {adapter}, {expected}')
                leg.update(revision=ref, workload=workload, repeat=i + 1, **metrics(leg['batch_ms']))
                report['measurements'].append(leg)
                print(json.dumps({k: v for k, v in leg.items() if k != 'batch_ms'}), flush=True)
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
