#!/usr/bin/env python3
"""Compare mixed CT16 stripes on the production painter (Linux offscreen Vulkan).

Run under agent-storage; no retail data, surface, window, or game process.
"""
from concurrent.futures import ThreadPoolExecutor
import argparse
import hashlib
import os
from pathlib import Path
import subprocess

from run_pc_scene_wgpu import G, R, ROOT, painter_sources


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--scale', choices=(1, 2), type=int, default=1,
                        help='canonical 1x compatibility storage, or historical diagnostic 2x')
    parser.add_argument('--ordered-classic-only', action='store_true', help='check the fitted color/depth target without the stripe matrix')
    args = parser.parse_args()
    scale = args.scale
    if args.ordered_classic_only and scale != 1:
        parser.error('ordered classic uses the canonical 1x layout')
    obj = Path(os.environ['AGENT_OBJ_DIR'])
    sdk = Path(os.environ.get('AT1_LINUX_WGPU_ROOT',
                             '/home/xipong/agent-work-main/toolchains/ps2-native-deps/linux-x64/wgpu-native-v29.0.1.1'))
    lib = (sdk/'lib/libwgpu_native.so').resolve(strict=True)
    # The 1x path uses the unmodified startup. The optional diagnostic 2x
    # exercises the historical subpixel sampler without a player window.
    code = (G/'gpu.cpp').read_text()
    if scale == 2:
        anchor = 'int requested_scale = 1;'
        if code.count(anchor) != 1:
            raise RuntimeError('headless raster scale anchor changed')
        code = code.replace(anchor, 'int requested_scale = 2;')
    # Intercept only the call in the renderer TU; production need not expose
    # an environment switch for this A/B or change the other GPU harnesses.
    code = '''#include "hwdraw.hpp"
namespace ps2::gs::gpu::hw {
void measured_scene_prepare(WGPUBuffer, SceneCommandAt = nullptr);
}
#define scene_prepare measured_scene_prepare
''' + code + '\n#undef scene_prepare\n'
    (obj/'mixed_stripes_offscreen_gpu.cpp').write_text(code)
    engine = R.parent/'engine'
    sources = [ROOT/'tests/ct16_mixed_stripes_wgpu.cpp', *painter_sources(obj)[1:], G/'authored_painter.cpp',
               *(engine/name for name in ('wgpu_scene.cpp', 'material_pipeline.cpp', 'texture_resource_manager.cpp', 'wgpu_effect.cpp', 'scene_renderer.cpp', 'hse_geometry.cpp'))]
    cxx = os.environ.get('CXX', 'clang++')
    flags = ['-std=c++20', '-O1', '-ffp-contract=off', '-DPS2_GPU', '-ffunction-sections', '-fdata-sections', '-pthread',
             *['-I'+str(p) for p in (obj,G,R/'src',R/'include',engine/'include',ROOT/'native',sdk/'include')]]

    def compile_one(src):
        target = obj/(src.stem+'.o')
        subprocess.run([cxx,*flags,'-c',src,'-o',target],check=True,timeout=180)
        return target

    with ThreadPoolExecutor(3) as pool:
        objects = list(pool.map(compile_one, sources))
    binary = obj/'ct16-mixed-stripes'
    wraps = ('QueueWriteBuffer', 'CommandEncoderBeginRenderPass', 'CommandEncoderBeginComputePass',
             'ComputePassEncoderSetPipeline', 'ComputePassEncoderDispatchWorkgroups',
             'RenderPassEncoderSetVertexBuffer', 'RenderPassEncoderSetScissorRect', 'RenderPassEncoderDraw')
    subprocess.run([cxx,*objects,*['-Wl,--wrap=wgpu'+w for w in wraps],'-Wl,--gc-sections','-pthread',
                    str(lib),'-Wl,-rpath,'+str(lib.parent),'-o',binary],check=True,timeout=120)
    env = {k:v for k,v in os.environ.items() if not k.startswith('PS2_') and k not in {'AT1_CLUT_BATCH_REFERENCE','AT1_WAVE_QA'}}
    env.update(XDG_RUNTIME_DIR=str(obj),XDG_CACHE_HOME=str(obj/'cache'),PS2_GPU_BACKEND='vulkan',
               PS2_GPU_FALLBACK='1',PS2_TILE_THREAD='0',PS2_GPU_SUBMIT_THREAD='0',PS2_DECODE_CACHE='0')
    if scale == 1:
        classic = subprocess.run([binary,obj/'ordered-classic','ordered-classic','1'],env={**env,'PS2_DECODE_CACHE':'1'},capture_output=True,text=True,timeout=120)
        print(classic.stdout,end='',flush=True)
        if classic.returncode or 'Validation Error' in classic.stderr:
            raise RuntimeError(f'ordered classic: exit {classic.returncode}\n{classic.stderr}')
        if args.ordered_classic_only:
            return
    cases = ('mixed', 'pressure', 'source-alias')
    if scale == 1:
        cases += ('dense-horizontal', 'dense-alias', 'dense-seal', 'dense-indexed')
    for case in cases:
        orders = []
        for leg in ('reference','candidate'):
            coalesce = int(case != 'mixed' and leg == 'candidate')
            scalar = int(case == 'mixed' and leg == 'reference')
            name = f'{case}-{leg}'
            proc = subprocess.run([binary,obj/name,case,str(scale)],
                                  env={**env,'AT1_CLUT_BATCH_REFERENCE':str(scalar),'AT1_CT16_COALESCE':str(coalesce)},
                                  capture_output=True, text=True, timeout=120)
            print(proc.stdout,end='',flush=True)
            if proc.returncode or 'Validation Error' in proc.stderr:
                raise RuntimeError(f'{name}: exit {proc.returncode}\n{proc.stderr}')
            if case != 'mixed':
                orders.append(proc.stdout.split('raster/CLUT=',1)[1].split()[0])
        if orders and orders[0] != orders[1]:
            raise RuntimeError(f'{case}: canonical dispatch order differs')
        for ext in ('gs','native','interim') if case == 'dense-seal' else ('gs','native'):
            a,b = ((obj/f'{case}-{leg}.{ext}').read_bytes() for leg in ('reference','candidate'))
            if a != b:
                raise RuntimeError(f'{case}: {ext} readback differs')
            print(f'{case} {ext}: {len(a)} identical bytes, sha256 {hashlib.sha256(a).hexdigest()}')


if __name__ == '__main__':
    main()
