#!/usr/bin/env python3
"""Verify bitwise native field midpoint and physical command savings on Vulkan."""
from concurrent.futures import ThreadPoolExecutor
import filecmp
import os
from pathlib import Path
import subprocess

from run_pc_scene_wgpu import G, R, ROOT, painter_sources


def main():
    obj = Path(os.environ['AGENT_OBJ_DIR'])
    out = Path(os.environ['AGENT_OUT_DIR'])
    sdk = Path(os.environ['AT1_LINUX_WGPU_ROOT'])
    library = (sdk / 'lib/libwgpu_native.so').resolve(strict=True)
    engine = ROOT / 'upstream/runtime/engine'
    # The fixture includes hwdraw.cpp to construct a tape without a retail capture.
    sources = [ROOT / 'tests/native_motion_field_wgpu.cpp', G / 'authored_painter.cpp',
               *(p for p in painter_sources(obj)[1:] if p != G / 'hwdraw.cpp'),
               *(engine / f'{name}.cpp' for name in ('wgpu_scene', 'material_pipeline', 'texture_resource_manager',
                                                    'wgpu_effect', 'scene_renderer', 'hse_geometry'))]
    cxx = os.environ.get('CXX', 'clang++')
    flags = ['-std=c++20', '-O0', '-UNDEBUG', '-ffp-contract=off', '-DPS2_GPU', '-ffunction-sections',
             '-fdata-sections', '-pthread', *['-I' + str(p) for p in
             (obj, G, R / 'src', R / 'include', ROOT / 'native', ROOT / 'tests', engine / 'include', sdk / 'include')]]

    def compile_one(source):
        target = obj / f'{source.stem}.o'
        subprocess.run([cxx, *flags, '-c', source, '-o', target], check=True, timeout=150)
        return target

    with ThreadPoolExecutor(3) as pool:
        objects = list(pool.map(compile_one, sources))
    binary = obj / 'native-motion-field'
    wraps = ('wgpuCommandEncoderBeginRenderPass', 'wgpuRenderPassEncoderDraw', 'wgpuQueueSubmit',
             'wgpuQueueSubmitForIndex', 'wgpuDeviceCreateTexture', 'wgpuCommandEncoderCopyTextureToTexture',
             'wgpuCommandEncoderBeginComputePass', 'wgpuDeviceCreateBindGroup', 'wgpuCommandEncoderClearBuffer',
             'wgpuDeviceCreateBuffer', 'wgpuCommandEncoderCopyBufferToBuffer',
             'wgpuRenderPassEncoderSetScissorRect', 'wgpuRenderPassEncoderSetPipeline',
             'wgpuRenderPassEncoderSetBindGroup', 'wgpuRenderPassEncoderSetVertexBuffer',
             'wgpuRenderPassEncoderSetBlendConstant')
    subprocess.run([cxx, *objects, '-Wl,--gc-sections', *['-Wl,--wrap=' + name for name in wraps],
                    '-pthread', library, '-Wl,-rpath,' + str(library.parent), '-o', binary], check=True, timeout=90)
    env = {k: v for k, v in os.environ.items() if not k.startswith(('PS2_', 'AT1_'))}
    env.update(XDG_RUNTIME_DIR=str(obj), XDG_CACHE_HOME=str(obj / 'cache'), PS2_GPU_BACKEND='vulkan',
               PS2_GPU_FALLBACK='1', PS2_TILE_THREAD='0', PS2_GPU_SUBMIT_THREAD='0')
    for route in ('serial', 'waves', 'waves-static', 'actor-serial', 'actor-cut', 'actor-wave-serial', 'actor-wave-cut', 'tiled-serial', 'tiled', 'mixed-serial', 'mixed', 'reuse-serial', 'reuse', 'aref-serial', 'aref'):
        settings = {'AT1_MOTION_REPLAY_SERIAL_QA': '1'} if route.endswith('serial') else {}
        if route=='waves-static':
            settings['AT1_FIELD_STATIC_BINDINGS_QA']='1'
        run = subprocess.run([binary, out / route, 'waves' if route=='waves-static' else route], env=env | settings,
                             capture_output=True, text=True, timeout=120)
        if run.returncode or 'Validation Error' in run.stderr or 'on Vulkan' not in run.stdout + run.stderr:
            raise RuntimeError(f'{route} exit {run.returncode}\n{run.stdout}{run.stderr}')
        print(run.stdout, end='', flush=True)
    assert filecmp.cmp(out / 'serial', out / 'waves', shallow=False), 'RGBA8/R32Uint/Depth32Float must match bitwise'
    assert filecmp.cmp(out / 'waves-static', out / 'waves', shallow=False), 'static and dynamic field layouts must match bitwise'
    assert filecmp.cmp(out / 'actor-serial', out / 'actor-cut', shallow=False), 'ACTR checkpoint must match full serial replay'
    assert filecmp.cmp(out / 'actor-wave-serial', out / 'actor-wave-cut', shallow=False), 'rebased actor wave must match full replay'
    assert filecmp.cmp(out / 'tiled-serial', out / 'tiled', shallow=False), 'tiled snapshots must preserve all three planes'
    assert filecmp.cmp(out / 'mixed-serial', out / 'mixed', shallow=False), 'fixed and moving bounds must preserve all three planes'
    assert filecmp.cmp(out / 'reuse-serial', out / 'reuse', shallow=False), 'snapshot reuse must preserve all three planes'
    assert filecmp.cmp(out / 'aref-serial', out / 'aref', shallow=False), 'ordered variable AREF must match all three planes'
    for sync in ('snapshot', 'in-place'):
        flags = {'AT1_AUTHORED_DEPTH_SNAPSHOT_QA': '1'} if sync == 'snapshot' else {}
        run = subprocess.run([binary, out / f'authored-{sync}', 'authored'], env=env | flags,
                             capture_output=True, text=True, timeout=120)
        if run.returncode or 'Validation Error' in run.stderr or 'on Vulkan' not in run.stdout + run.stderr:
            raise RuntimeError(f'authored/{sync} exit {run.returncode}\n{run.stdout}{run.stderr}')
        print(run.stdout, end='', flush=True)
    assert filecmp.cmp(out / 'authored-snapshot', out / 'authored-in-place', shallow=False), \
        'Authored replay exact-depth sync must match all three planes bitwise'
    # Source endpoints and fractional origins, including the custom 16:10
    # projection, use the independent original CPU vertex/material reference.
    for aspect in ('1', '.75', '.8333333333333333'):
        for quarter in range(5):
            images = []
            for route in ('serial', 'waves'):
                image = out / f'paired-{aspect}-{quarter}-{route}'
                settings = {'AT1_MOTION_REPLAY_SERIAL_QA': '1'} if route == 'serial' else {}
                run = subprocess.run([binary, image, route, str(quarter), aspect], env=env | settings,
                                     capture_output=True, text=True, timeout=120)
                if run.returncode or 'Validation Error' in run.stderr:
                    raise RuntimeError(f'{aspect} {quarter}/4 {route}: {run.stdout}{run.stderr}')
                images.append(image)
            assert filecmp.cmp(*images, shallow=False), f'{aspect} {quarter}/4 source/paired GPU planes differ'
            print(f'paired GPU == CPU: projection={aspect} sample={quarter}/4', flush=True)



if __name__ == '__main__':
    main()
