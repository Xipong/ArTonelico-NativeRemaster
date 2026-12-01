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
             'at1HalDeviceCreateBindGroup', 'at1HalEncoderClearBuffer', 'at1HalDeviceCreateBuffer',
             'at1HalQueueWriteBuffer', 'at1HalQueueWriteRgba8MipChain', 'at1HalEncoderSealBufferPrefix',
             'at1HalComputePassDispatchWorkgroups', 'at1HalEncoderBeginComputePass', 'at1HalRenderPassDrawWithState',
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
