#!/usr/bin/env python3
"""Run native prefix retention and independent attachment pixel oracles on headless Vulkan."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from wgpu_test_support import G, R, ROOT, painter_sources


def records(output, kind):
    return [dict(word.split('=', 1) for word in line.split()[1:])
            for line in output.splitlines() if line.startswith(f'[{kind}] ')]


def verify_draw_frame(stdout, stderr):
    frames = records(stderr, 'draw-frame')
    witnesses = records(stdout, 'draw-frame-witness')
    if len(frames) != 1 or len(witnesses) != 1:
        raise RuntimeError(f'expected one full frame and its independent witness\n{stdout}{stderr}')
    actual, expected = frames[0], witnesses[0]
    indirect_visible = int(expected.pop('indirect_visible'))
    differences = {name: (value, actual.get(name)) for name, value in expected.items() if actual.get(name) != value}
    if differences or int(actual['coverage_passes']) <= 0:
        raise RuntimeError(f'full-frame draw telemetry disagrees with renderer inputs and HAL calls: {differences}\n'
                           f'{stdout}{stderr}')

    boundaries = records(stderr, 'world-bucket-boundary')
    gpu_buckets = records(stderr, 'draw-indirect-bucket')
    frame_key = lambda record: tuple(record[k] for k in ('route', 'source', 'next', 'serial'))
    bucket_key = lambda record: tuple(record[k] for k in ('flush', 'block', 'bucket'))
    if len(boundaries) != int(actual['material_buckets']) or any(
        frame_key(record) != frame_key(actual) for record in boundaries + gpu_buckets
    ):
        raise RuntimeError(f'bucket records must match their complete frame\n{stdout}{stderr}')

    indirect = {bucket_key(row): int(row['records']) for row in boundaries if row['kind'] == 'indirect'}
    if len(gpu_buckets) != len(indirect) or {bucket_key(row) for row in gpu_buckets} != indirect.keys():
        raise RuntimeError(f'each submitted indirect bucket must have one GPU result\n{stdout}{stderr}')
    if sum(indirect.values()) != int(actual['indirect_candidates']):
        raise RuntimeError(f'indirect buckets must account for the full input roster\n{stdout}{stderr}')
    if actual['route'] == 'sample' and not any(int(row['block']) > 0 for row in gpu_buckets):
        raise RuntimeError(f'sampled fixture must exercise more than one GPU block in a flush\n{stdout}{stderr}')

    for bucket in gpu_buckets:
        reported = bucket['visible_candidates']
        roster = [] if reported == '-' else [int(index) for index in reported.split(',')]
        first = int(bucket['first_candidate'])
        end = first + indirect[bucket_key(bucket)]
        if len(set(roster)) != int(bucket['visible']) or not all(first <= index < end for index in roster):
            raise RuntimeError(f'GPU roster must contain unique members of its own bucket\n{stdout}{stderr}')

    if (sum(int(bucket['draws']) for bucket in gpu_buckets) != int(actual['indirect_draws']) or
        sum(int(bucket['visible']) for bucket in gpu_buckets) != indirect_visible):
        raise RuntimeError(f'GPU buckets must aggregate all surviving instances and draws\n{stdout}{stderr}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--optimize', action='store_true', help='compile the production renderer with -O2')
    parser.add_argument('--pc-material-only', action='store_true', help='exclude unrelated fixtures when comparing old production revisions')
    parser.add_argument('--build-only', action='store_true', help='build the fixture binary without running a case')
    parser.add_argument('fixtures', nargs='*')
    args = parser.parse_args()
    obj = Path(os.environ['AGENT_OBJ_DIR'])
    obj.mkdir(parents=True, exist_ok=True)
    sdk = Path(os.environ['AT1_LINUX_WGPU_ROOT'])
    library = (sdk / 'lib/libat1_wgpu_hal.so').resolve(strict=True)
    engine = R.parent / 'engine'
    sources = [Path(__file__).with_name('native_motion_prefix_wgpu.cpp'), G / 'authored_painter.cpp',
               *(p for p in painter_sources(obj) if p != G / 'hwdraw.cpp'),
               *(engine / f'{name}.cpp' for name in ('wgpu_scene', 'material_pipeline', 'texture_resource_manager',
                                                    'wgpu_effect', 'scene_renderer', 'hse_geometry'))]
    cxx = os.environ.get('CXX', 'clang++')
    flags = ['-std=c++20', '-O2' if args.optimize else '-O0', '-UNDEBUG', '-ffp-contract=off', '-DPS2_GPU', '-ffunction-sections',
             '-fdata-sections', '-pthread', *['-I' + str(p) for p in
             (obj, G, R / 'src', R / 'include', ROOT / 'native', ROOT / 'tests', engine / 'include', sdk / 'include')]]

    if args.pc_material_only:
        flags.append('-DAT1_NATIVE_PC_ONLY')

    def compile_one(source):
        target = obj / f'{source.stem}.o'
        subprocess.run([cxx, *flags, '-c', source, '-o', target], check=True, timeout=240 if args.optimize else 150)
        return target

    with ThreadPoolExecutor(3) as pool:
        objects = list(pool.map(compile_one, sources))
    binary = obj / 'native-motion-prefix'
    wraps = ('at1HalEncoderBeginRenderPass', 'at1HalSubmit', 'at1HalDeviceCreateTexture', 'at1HalEncoderCopyTextureToTexture',
             'at1HalQueueWriteRgba8MipChain',
             'at1HalComputePassDispatchWorkgroups', 'at1HalRenderPassDrawWithState',
             'at1HalRenderPassDrawIndirectWithState', 'at1HalRenderPassDrawIndirectCountWithState',
             'at1HalDeviceCreateRenderPipeline')
    subprocess.run([cxx, *objects, '-Wl,--gc-sections', *['-Wl,--wrap=' + name for name in wraps],
                    '-pthread', library, '-Wl,-rpath,' + str(library.parent), '-o', binary], check=True, timeout=90)
    if args.build_only:
        print(binary, flush=True)
        return
    env = {k: v for k, v in os.environ.items() if not k.startswith(('PS2_', 'AT1_'))}
    env.update(XDG_RUNTIME_DIR=str(obj), XDG_CACHE_HOME=str(obj / 'cache'), PS2_GPU_BACKEND='vulkan',
               AT1_TEST_SOFTWARE_ADAPTER='1', PS2_TILE_THREAD='0', PS2_GPU_SUBMIT_THREAD='0')
    def run_fixture(fixture):
        output = []
        args = [binary, fixture] if fixture is not None else [binary]
        selected = env
        if fixture == 'native-surface-capture-2x':
            selected = env | {'PS2_SCALE': '2'}
        if fixture == 'scene-fork-liveness':
            selected = env | {'AT1_RENDER_TAIL_TRACE': '22:22'}
        if fixture in ('native-draw-frame', 'native-draw-sample'):
            source = '531'
            args.append(source)
            selected = env | {'AT1_RENDER_TAIL_TRACE': f'{source}:{source}', 'AT1_WORLD_DRAW_SPLIT_TRACE': '1'}
        if fixture == 'native-depth-owner-snapshot':
            selected = env | {'AT1_AUTHORED_DEPTH_SNAPSHOT_QA': '1'}
        submit_modes = ('0', '1') if fixture == 'resident-materials' else ('0',)
        for submit_mode in submit_modes:
            run = subprocess.run(args, env=selected | {'PS2_GPU_SUBMIT_THREAD': submit_mode},
                                 capture_output=True, text=True, timeout=120)
            if run.returncode or 'Validation Error' in run.stderr or 'on Vulkan' not in run.stdout + run.stderr:
                raise RuntimeError(f'prefix ({fixture or "all"}, submit={submit_mode}) '
                                   f'exit {run.returncode}\n{run.stdout}{run.stderr}')
            if fixture == 'scene-fork-liveness':
                counts = {'scene-fork-copy': 5, 'scene-fork-dead-color': 4, 'scene-fork-authored': 2,
                          'scene-fork-before-encode-boundary': 2, 'scene-fork-rgb24': 2,
                          'scene-fork-raster-motion-depth': 1}
                for kind, count in counts.items():
                    if run.stderr.count(f'[at1-tail] kind={kind} frame=22 a=1 b=8192 ') != count:
                        raise RuntimeError(f'incorrect {kind} attribution for retained color\n{run.stderr}')
            if fixture in ('native-draw-frame', 'native-draw-sample'):
                verify_draw_frame(run.stdout, run.stderr)
            output.append(run.stdout)
            output.extend(line + '\n' for line in run.stderr.splitlines()
                          if '[motion-authored-depth]' in line)
        return ''.join(output)

    workers = min(2, max(1, int(os.environ.get('AT1_TEST_CASE_JOBS', '1'))))
    with ThreadPoolExecutor(max_workers=workers) as pool:
        for log in pool.map(run_fixture, args.fixtures or [None]):
            print(log, end='', flush=True)


if __name__ == '__main__':
    main()
