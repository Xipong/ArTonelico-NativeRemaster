#!/usr/bin/env python3
"""Check ordinary field raster, depth, clear/scanout and authored source ownership on Vulkan."""
import argparse
import os
from pathlib import Path
import subprocess

from native_renderer_build import build_painter
from vulkan_test_support import SDK_ROOT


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
    wraps = ('at1VkEncoderBeginRenderPass', 'at1VkEncoderDispatch', 'at1VkSubmit',
             'at1VkDeviceCreateBuffer', 'at1VkUploadBuffer', 'at1VkEncoderSealUpload',
             'at1VkDeviceCreateTexture', 'at1VkDeviceCreateComputePipeline')
    binary = build_painter(obj / 'qmap-apron', Path(__file__).with_name('qmap_apron_vulkan.cpp'),
                           lib, sdk / 'include', flags=('-O1', '-DAT1_NATIVE_VULKAN_WITH_RENDERER'), wraps=wraps)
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
        try:
            run = subprocess.run([binary, case], env=env | settings, capture_output=True, text=True, timeout=120)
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
