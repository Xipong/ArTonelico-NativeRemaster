#!/usr/bin/env python3
"""Check ordinary field raster, depth, clear/scanout and authored source ownership on WGPU."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess

from wgpu_test_support import G, R, ROOT, painter_sources


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--complete-motion-only', action='store_true',
                        help='exercise only the exact seal, mixed-source midpoint and refusal cases')
    parser.add_argument('--world-motion-only', action='store_true',
                        help='check resident Qmap resources and camera sampling on Vulkan')
    parser.add_argument('--particle-motion-only', action='store_true',
                        help='check resident source particle transforms and dirty sampling on Vulkan')
    parser.add_argument('--dialogue-motion-only', action='store_true',
                        help='check held native dialogue with moving meshes and depth')
    parser.add_argument('--world-uv-only', action='store_true',
                        help='check resident HiP UV dependencies and source-state sampling on Vulkan')
    parser.add_argument('--stock-stream-only', action='store_true',
                        help='check a 545-draw ordered stock stream, page uploads and exact RGBA/depth')
    args = parser.parse_args()
    obj = Path(os.environ['AGENT_OBJ_DIR'])
    sdk = Path(os.environ.get('AT1_LINUX_WGPU_ROOT', str(
        ROOT.parents[1] / 'toolchains/ps2-native-deps/linux-x64/wgpu-native-v29.0.1.1')))
    lib = (sdk / 'lib/libwgpu_native.so').resolve(strict=True)
    engine = ROOT / 'upstream/runtime/engine'
    sources = [ROOT / 'tests/qmap_apron_wgpu.cpp', *painter_sources(obj), G / 'authored_painter.cpp',
               *(engine / name for name in ('wgpu_scene.cpp', 'material_pipeline.cpp', 'texture_resource_manager.cpp',
                   'wgpu_effect.cpp', 'scene_renderer.cpp', 'hse_geometry.cpp'))]
    cxx = os.environ.get('CXX', 'clang++')
    flags = ['-std=c++20', '-O1', '-ffp-contract=off', '-DPS2_GPU', '-ffunction-sections', '-fdata-sections', '-pthread',
             *['-I' + str(p) for p in (obj, G, R/'src', R/'include', ROOT/'native', engine/'include', sdk/'include')]]

    def compile_one(src):
        target = obj / (src.stem + '.o')
        subprocess.run([cxx, *flags, '-c', src, '-o', target], check=True, timeout=180)
        return target

    with ThreadPoolExecutor(3) as pool:
        objects = list(pool.map(compile_one, sources))
    binary = obj / 'qmap-apron'
    subprocess.run([cxx, *objects, '-Wl,--gc-sections,--wrap=wgpuCommandEncoderBeginRenderPass,--wrap=wgpuCommandEncoderBeginComputePass',
                    '-Wl,--wrap=wgpuQueueSubmit,--wrap=wgpuQueueSubmitForIndex',
                    '-Wl,--wrap=wgpuDeviceCreateBuffer,--wrap=wgpuQueueWriteBuffer,--wrap=wgpuCommandEncoderCopyBufferToBuffer',
                    '-Wl,--wrap=wgpuDeviceCreateTexture,--wrap=wgpuTextureAddRef,--wrap=wgpuTextureRelease',
                    '-pthread',
                    str(lib), '-Wl,-rpath,' + str(lib.parent), '-o', binary], check=True, timeout=120)
    env = {k: v for k, v in os.environ.items() if not k.startswith('PS2_')}
    env.update(XDG_RUNTIME_DIR=str(obj), XDG_CACHE_HOME=str(obj/'cache'), PS2_GPU_BACKEND='vulkan',
               PS2_GPU_FALLBACK='1', PS2_TILE_THREAD='0', PS2_GPU_SUBMIT_THREAD='0', PS2_DECODE_CACHE='0')
    cases = ['stock-stream', 'world-qmap-motion', 'world-uv-motion', 'particle-motion', 'complete-motion', 'actor-cel-motion', 'ordinary-actor-cel-motion']
    cases += ['dialogue-motion', 'ordinary-dialogue-motion']
    if not args.complete_motion_only:
        cases += ['center-clip', 'alpha-edge', 'depth-layers', 'target-pressure']
    if args.world_motion_only:
        cases = ['world-qmap-motion']
    if args.particle_motion_only:
        cases = ['particle-motion']
    if args.world_uv_only:
        cases = ['world-uv-motion']
    if args.dialogue_motion_only:
        cases = ['dialogue-motion', 'ordinary-dialogue-motion']
    if args.stock_stream_only:
        cases = ['stock-stream']
    failures = []
    for case in cases:
        settings = {'AT1_MOTION_INGRESS_TRACE': '52601:52607'} if case == 'ordinary-actor-cel-motion' else {}
        if case == 'world-qmap-motion':
            settings = {'AT1_MOTION_INGRESS_TRACE': '69801:69856', 'PS2_DECODE_CACHE': '1'}
        run = subprocess.run([binary, case], env=env | settings, capture_output=True, text=True, timeout=120)
        if run.returncode or 'Validation Error' in run.stderr:
            failures.append(f'offscreen ordinary field {case} exit {run.returncode}\n{run.stdout}{run.stderr}')
        else:
            if case == 'world-qmap-motion':
                assert 'on Vulkan' in run.stderr + run.stdout, run.stderr
                for left in (69801, 69809, 69817, 69825, 69833, 69841, 69849):
                    right=left+2 if left==69817 else left+1
                    pairs = [line for line in run.stderr.splitlines()
                             if line.startswith(f'[motion-pair] left={left} right={right} result=moving ')]
                    nodes = 8 if left == 69849 else 1
                    assert len(pairs) == 1 and pairs[0].endswith(f' world_nodes={nodes}'), run.stderr
                    print(pairs[0], flush=True)
            elif settings:
                pairs = [line for line in run.stderr.splitlines()
                         if line.startswith('[motion-pair] left=52601 right=52602 result=moving ')]
                assert len(pairs) == 1 and pairs[0].endswith(' world_nodes=1'), run.stderr
            print(run.stdout, end='', flush=True)
    if failures:
        raise RuntimeError('\n'.join(failures))


if __name__ == '__main__':
    main()
