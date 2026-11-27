#!/usr/bin/env python3
"""Replay the ordered Qmap side-quad consumer in the pinned offscreen WGPU renderer."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess

from run_pc_scene_wgpu import G, R, ROOT, painter_sources


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--resolution', choices=('1280x720', '1281x721', '2560x1440'), default='1281x721',
                        help='physical render extent for the material tests; default exercises odd fractional edges')
    parser.add_argument('--authored-suffix', action='store_true',
                        help='also exercise the private author history across real WGPU submissions')
    args = parser.parse_args()
    obj = Path(os.environ['AGENT_OBJ_DIR'])
    sdk = Path(os.environ.get('AT1_LINUX_WGPU_ROOT', str(
        ROOT.parents[1] / 'toolchains/ps2-native-deps/linux-x64/wgpu-native-v29.0.1.1')))
    lib = (sdk / 'lib/libwgpu_native.so').resolve(strict=True)
    engine = ROOT / 'upstream/runtime/engine'
    sources = [ROOT / 'tests/qmap_apron_wgpu.cpp', *painter_sources(obj)[1:], G / 'authored_painter.cpp',
               *(engine / name for name in ('wgpu_scene.cpp', 'material_pipeline.cpp', 'texture_resource_manager.cpp', 'wgpu_effect.cpp', 'scene_renderer.cpp', 'hse_geometry.cpp'))]
    cxx = os.environ.get('CXX', 'clang++')
    flags = ['-std=c++20', '-O1', '-ffp-contract=off', '-DPS2_GPU', '-ffunction-sections', '-fdata-sections', '-pthread',
             *['-I' + str(p) for p in (obj, G, R/'src', R/'include', ROOT/'native', engine/'include', sdk/'include')]]

    if args.authored_suffix:
        flags += ['-DAT1_NATIVE_MODEL_SHADOW', '-DAT1_HSE_SHADOW']

    def compile_one(src):
        target = obj / (src.stem + '.o')
        subprocess.run([cxx, *flags, '-c', src, '-o', target], check=True, timeout=180)
        return target

    with ThreadPoolExecutor(3) as pool:
        objects = list(pool.map(compile_one, sources))
    binary = obj / 'qmap-apron'
    subprocess.run([cxx, *objects, '-Wl,--gc-sections,--wrap=wgpuCommandEncoderBeginRenderPass',
                    '-Wl,--wrap=wgpuQueueSubmit,--wrap=wgpuQueueSubmitForIndex',
                    '-Wl,--wrap=wgpuCommandEncoderCopyTextureToTexture,--wrap=wgpuRenderPassEncoderDraw,--wrap=_Znwm',
                    '-Wl,--wrap=wgpuDeviceCreateRenderPipeline',
                    '-pthread',
                    str(lib), '-Wl,-rpath,' + str(lib.parent), '-o', binary], check=True, timeout=120)
    env = {k: v for k, v in os.environ.items() if not k.startswith('PS2_')}
    env.update(XDG_RUNTIME_DIR=str(obj), XDG_CACHE_HOME=str(obj/'cache'), PS2_GPU_BACKEND='vulkan',
               PS2_GPU_FALLBACK='1', PS2_TILE_THREAD='0', PS2_GPU_SUBMIT_THREAD='0', PS2_DECODE_CACHE='0')
    env.pop('AT1_MODEL_MOTION_SHADOW', None)
    if args.authored_suffix:
        env['AT1_MODEL_MOTION_SHADOW'] = '1'
    for case in (args.resolution, 'pipeline-refusal', 'center-clip', 'alpha-edge', 'depth-layers'):
        run = subprocess.run([binary, case], env=env, capture_output=True, text=True, timeout=120)
        if run.returncode or 'Validation Error' in run.stderr:
            raise RuntimeError(f'offscreen Qmap apron {case} exit {run.returncode}\n{run.stdout}{run.stderr}')
        print(run.stdout, end='', flush=True)


if __name__ == '__main__':
    main()
