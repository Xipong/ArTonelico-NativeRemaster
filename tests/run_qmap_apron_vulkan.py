#!/usr/bin/env python3
"""Check ordinary field raster, depth, clear/scanout and authored source ownership on Vulkan."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
import shutil
from pathlib import Path
import subprocess

from vulkan_test_support import G, R, ROOT, SDK_ROOT, painter_sources


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--complete-motion-only', action='store_true',
                        help='exercise only the exact seal, mixed-source midpoint and refusal cases')
    parser.add_argument('--world-motion-only', action='store_true',
                        help='check resident Qmap resources and camera sampling on Vulkan')
    parser.add_argument('--particle-motion-only', action='store_true',
                        help='check resident source particle transforms and dirty sampling on Vulkan')
    parser.add_argument('--mirrored-particle-motion-only', action='store_true',
                        help='check mirrored particle endpoint and midpoint pixels across unload')
    parser.add_argument('--dialogue-motion-only', action='store_true',
                        help='check held native dialogue with moving meshes and depth')
    parser.add_argument('--world-uv-only', action='store_true',
                        help='check resident HiP UV dependencies and source-state sampling on Vulkan')
    parser.add_argument('--world-uv-history-only', action='store_true',
                        help='check exact retained UV values and recursive producers independently of raster sampling')
    parser.add_argument('--stock-stream-only', action='store_true',
                        help='check a 545-draw ordered stock stream, page uploads and exact RGBA/depth')
    parser.add_argument('--ordinary-pixels-only', action='store_true',
                        help='check pixels of native primitives and framebuffer feedback')
    args = parser.parse_args()
    obj = Path(os.environ['AGENT_OBJ_DIR'])
    sdk = Path(os.environ.get('AT1_LINUX_VULKAN_ROOT') or
               SDK_ROOT / 'ps2-native-deps/linux-x64/at1-vulkan').expanduser().resolve()
    lib = (sdk / 'lib/libat1_vulkan.so').resolve(strict=True)
    engine = ROOT / 'upstream/runtime/engine'
    sources = [ROOT / 'tests/qmap_apron_vulkan.cpp', *painter_sources(obj), G / 'authored_painter.cpp',
               *(engine / name for name in ('vulkan_scene.cpp', 'material_pipeline.cpp', 'texture_resource_manager.cpp',
                   'vulkan_effect.cpp', 'scene_renderer.cpp', 'hse_geometry.cpp'))]
    cxx = os.environ.get('CXX', 'clang++')
    flags = ['-std=c++20', '-O1', '-ffp-contract=off', '-DAT1_NATIVE_VULKAN_WITH_RENDERER', '-ffunction-sections', '-fdata-sections', '-pthread',
             *['-I' + str(p) for p in (obj, G, R/'src', R/'include', ROOT/'native', engine/'include', sdk/'include')]]

    def compile_one(src):
        target = obj / (src.stem + '.o')
        subprocess.run([cxx, *flags, '-c', src, '-o', target], check=True, timeout=180)
        return target

    with ThreadPoolExecutor(3) as pool:
        objects = list(pool.map(compile_one, sources))
    binary = obj / 'qmap-apron'
    subprocess.run([cxx, *objects, '-Wl,--gc-sections,--wrap=at1VkEncoderBeginRenderPass,--wrap=at1VkEncoderDispatch',
                    '-Wl,--wrap=at1VkSubmit',
                    '-Wl,--wrap=at1VkDeviceCreateBuffer,--wrap=at1VkUploadBuffer,--wrap=at1VkEncoderSealUpload',
                    '-Wl,--wrap=at1VkDeviceCreateTexture,--wrap=at1VkDeviceCreateComputePipeline',
                    '-pthread',
                    str(lib), '-Wl,-rpath,' + str(lib.parent), '-o', binary], check=True, timeout=120)
    env = {k: v for k, v in os.environ.items() if not k.startswith('PS2_')}
    env.update(XDG_RUNTIME_DIR=str(obj), XDG_CACHE_HOME=str(obj/'cache'),
               AT1_TEST_SOFTWARE_ADAPTER='1', PS2_TILE_THREAD='0')
    cases = ['stock-stream', 'world-qmap-motion', 'world-uv-motion', 'particle-motion', 'complete-motion', 'actor-cel-motion', 'ordinary-actor-cel-motion']
    cases += ['mirrored-particle-motion', 'dialogue-motion', 'ordinary-dialogue-motion',
              'center-clip', 'alpha-edge', 'depth-layers', 'ordinary-discrete', 'ordinary-feedback']
    if args.complete_motion_only:
        cases = ['complete-motion']
    elif args.world_motion_only:
        cases = ['world-qmap-motion']
    if args.particle_motion_only:
        cases = ['particle-motion']
    if args.mirrored_particle_motion_only:
        cases = ['mirrored-particle-motion']
    if args.world_uv_only:
        cases = ['world-uv-motion']
    if args.world_uv_history_only:
        cases = ['world-uv-history']
    if args.dialogue_motion_only:
        cases = ['dialogue-motion', 'ordinary-dialogue-motion']
    if args.stock_stream_only:
        cases = ['stock-stream']
    if args.ordinary_pixels_only:
        cases = ['ordinary-discrete', 'ordinary-feedback']
    def run_case(case):
        settings = {'AT1_MOTION_INGRESS_TRACE': '52601:52607'} if case == 'ordinary-actor-cel-motion' else {}
        if case == 'world-qmap-motion':
            settings = {'AT1_MOTION_INGRESS_TRACE': '69801:69856'}
        command = [str(binary), case]
        gdb = shutil.which('gdb') if os.environ.get('AT1_QMAP_TIMEOUT_BACKTRACE') else None
        if gdb:
            # Interrupt the inferior before the outer deadline so a blocked
            # render/submit thread has a stack in the CI log.
            timer = ('python import os, signal, threading; '
                     't=threading.Timer(100, lambda: os.kill(os.getpid(), signal.SIGINT)); '
                     't.daemon=True; t.start()')
            command = [gdb, '--batch', '--return-child-result', '-ex', timer, '-ex', 'run',
                       '-ex', 'thread apply all bt 12', '--args', *command]
        try:
            run = subprocess.run(command, env=env | settings, capture_output=True, text=True, timeout=120)
        except subprocess.TimeoutExpired as error:
            def output(data):
                return data.decode(errors='replace') if isinstance(data, bytes) else data or ''
            raise RuntimeError(f'{case} timed out after 120 s\n{output(error.stdout)}\n{output(error.stderr)}') from error
        return case, run

    failures = []
    workers = min(2, max(1, int(os.environ.get('AT1_TEST_CASE_JOBS', '1'))))
    with ThreadPoolExecutor(max_workers=workers) as pool:
        for case, run in pool.map(run_case, cases):
            if run.returncode or 'Validation Error' in run.stderr:
                failures.append(f'offscreen ordinary field {case} exit {run.returncode}\n{run.stdout}{run.stderr}')
            else:
                assert '[gpu] graphics API: Vulkan' in run.stderr + run.stdout, run.stderr
                print(run.stdout, end='', flush=True)
    if failures:
        raise RuntimeError('\n'.join(failures))


if __name__ == '__main__':
    main()
