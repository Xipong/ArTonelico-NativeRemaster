#!/usr/bin/env python3
"""Check ordinary field raster, depth, clear/scanout and authored source ownership on WGPU."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess

from run_pc_scene_wgpu import G, R, ROOT, painter_sources


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--authored-suffix', action='store_true',
                        help='also exercise authored source history across real WGPU submissions')
    parser.add_argument('--complete-motion-only', action='store_true',
                        help='exercise only the exact seal, mixed-source midpoint and refusal cases')
    parser.add_argument('--world-motion-only', action='store_true',
                        help='check the pre-projection Qmap strip from real kick intake to Vulkan')
    args = parser.parse_args()
    obj = Path(os.environ['AGENT_OBJ_DIR'])
    sdk = Path(os.environ.get('AT1_LINUX_WGPU_ROOT', str(
        ROOT.parents[1] / 'toolchains/ps2-native-deps/linux-x64/wgpu-native-v29.0.1.1')))
    lib = (sdk / 'lib/libwgpu_native.so').resolve(strict=True)
    engine = ROOT / 'upstream/runtime/engine'
    sources = [ROOT / 'tests/qmap_apron_wgpu.cpp', *painter_sources(obj)[1:], G / 'authored_painter.cpp',
               *(engine / name for name in ('wgpu_scene.cpp', 'material_pipeline.cpp', 'texture_resource_manager.cpp',
                   'wgpu_effect.cpp', 'scene_renderer.cpp', 'hse_geometry.cpp'))]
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
    wrap_material = ['-Wl,--wrap=wgpuDeviceCreateBindGroup'] if args.authored_suffix else []
    subprocess.run([cxx, *objects, '-Wl,--gc-sections,--wrap=wgpuCommandEncoderBeginRenderPass',
                    '-Wl,--wrap=wgpuQueueSubmit,--wrap=wgpuQueueSubmitForIndex',
                    '-Wl,--wrap=wgpuDeviceCreateBuffer,--wrap=wgpuQueueWriteBuffer',
                    '-Wl,--wrap=wgpuDeviceCreateTexture,--wrap=wgpuTextureAddRef,--wrap=wgpuTextureRelease',
                    *wrap_material,
                    '-pthread',
                    str(lib), '-Wl,-rpath,' + str(lib.parent), '-o', binary], check=True, timeout=120)
    env = {k: v for k, v in os.environ.items() if not k.startswith('PS2_')}
    env.update(XDG_RUNTIME_DIR=str(obj), XDG_CACHE_HOME=str(obj/'cache'), PS2_GPU_BACKEND='vulkan',
               PS2_GPU_FALLBACK='1', PS2_TILE_THREAD='0', PS2_GPU_SUBMIT_THREAD='0', PS2_DECODE_CACHE='0')
    env.pop('AT1_MODEL_MOTION_SHADOW', None)
    if args.authored_suffix:
        env['AT1_MODEL_MOTION_SHADOW'] = '1'
    cases = ['world-qmap-motion', 'complete-motion', 'owner-cell-motion', 'actor-cel-motion',
             'ordered-field-motion', 'ordinary-actor-cel-motion']
    if not args.complete_motion_only:
        cases += ['center-clip', 'alpha-edge', 'depth-layers', 'target-pressure']
    if args.authored_suffix:
        cases.append('authored-suffix')
    if args.world_motion_only:
        cases = ['world-qmap-motion']
    failures = []
    for case in cases:
        settings = {'AT1_MOTION_INGRESS_TRACE': '52601:52607'} if case == 'ordinary-actor-cel-motion' else {}
        if case == 'world-qmap-motion':
            settings = {'AT1_MOTION_INGRESS_TRACE': '69801:69832', 'PS2_DECODE_CACHE': '1'}
        run = subprocess.run([binary, case], env=env | settings, capture_output=True, text=True, timeout=120)
        if run.returncode or 'Validation Error' in run.stderr:
            failures.append(f'offscreen ordinary field {case} exit {run.returncode}\n{run.stdout}{run.stderr}')
        else:
            if case == 'world-qmap-motion':
                assert 'on Vulkan' in run.stderr + run.stdout, run.stderr
                for left in (69801, 69809, 69817, 69825):
                    pairs = [line for line in run.stderr.splitlines()
                             if line.startswith(f'[motion-pair] left={left} right={left + 1} result=moving ')]
                    assert len(pairs) == 1 and pairs[0].endswith(' preprojection_qmap=1'), run.stderr
                    print(pairs[0], flush=True)
            elif settings:
                assert ('left=52601 right=52602 part=000 result=moving indexed=13/13 mode=0/0 '
                        'linear=1/1 quad=1/1 distinct_lease=1') in run.stderr, run.stderr
            print(run.stdout, end='', flush=True)
    if failures:
        raise RuntimeError('\n'.join(failures))


if __name__ == '__main__':
    main()
