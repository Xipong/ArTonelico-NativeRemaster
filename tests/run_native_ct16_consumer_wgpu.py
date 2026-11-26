#!/usr/bin/env python3
"""Run the real native CT16 consumer and packed-tap oracle on Linux Vulkan."""
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import re
import subprocess

from run_pc_scene_wgpu import G, R, ROOT, painter_sources


def main():
    obj = Path(os.environ['AGENT_OBJ_DIR'])
    sdk = Path(os.environ.get('AT1_LINUX_WGPU_ROOT',
                              '/home/xipong/agent-work-main/toolchains/ps2-native-deps/linux-x64/wgpu-native-v29.0.1.1'))
    lib = (sdk/'lib/libwgpu_native.so').resolve(strict=True)
    engine = ROOT/'upstream/runtime/engine'
    sources = [ROOT/'tests/native_ct16_consumer_wgpu.cpp', *painter_sources(obj)[1:], G/'authored_painter.cpp',
               *(engine/name for name in ('wgpu_scene.cpp', 'material_pipeline.cpp', 'texture_resource_manager.cpp', 'wgpu_effect.cpp', 'scene_renderer.cpp', 'hse_geometry.cpp'))]
    cxx = os.environ.get('CXX', 'clang++')
    flags = ['-std=c++20', '-O1', '-ffp-contract=off', '-DPS2_GPU', '-ffunction-sections', '-fdata-sections', '-pthread',
             *['-I'+str(p) for p in (obj, G, R/'src', R/'include', ROOT/'native', engine/'include', sdk/'include')]]

    def compile_one(src):
        target = obj/(src.stem+'.o')
        subprocess.run([cxx, *flags, '-c', src, '-o', target], check=True, timeout=180)
        return target

    with ThreadPoolExecutor(3) as pool:
        objects = list(pool.map(compile_one, sources))
    binary = obj/'native-ct16-consumer'
    subprocess.run([cxx,*objects,'-Wl,--gc-sections,--wrap=wgpuCommandEncoderBeginRenderPass',
                    '-Wl,--wrap=wgpuQueueSubmit,--wrap=wgpuQueueSubmitForIndex','-pthread',
                    str(lib),'-Wl,-rpath,'+str(lib.parent),'-o',binary],
                   check=True, timeout=120)
    env = {k:v for k,v in os.environ.items() if not k.startswith('PS2_') and k!='AT1_AUTHORED_SCENE_EXPAND_QA'}
    env.update(XDG_RUNTIME_DIR=str(obj), XDG_CACHE_HOME=str(obj/'cache'), PS2_GPU_BACKEND='vulkan',
               PS2_GPU_FALLBACK='1', PS2_TILE_THREAD='0', PS2_GPU_SUBMIT_THREAD='0', PS2_DECODE_CACHE='0')
    authored = subprocess.run([binary, '--authored-batch'], env=env, capture_output=True, text=True, timeout=120)
    if authored.returncode or 'Validation Error' in authored.stderr:
        raise RuntimeError(f'offscreen authored batch exit {authored.returncode}\n{authored.stderr}')
    print(authored.stdout, end='', flush=True)
    for cap, switch in ((32, {}), (192, {'AT1_AUTHORED_SCENE_EXPAND_QA': '1'})):
        capacity = subprocess.run([binary, '--authored-capacity', str(cap)], env={**env, **switch},
                                  capture_output=True, text=True, timeout=120)
        if capacity.returncode or 'Validation Error' in capacity.stderr:
            raise RuntimeError(f'offscreen authored capacity {cap} exit {capacity.returncode}\n{capacity.stderr}')
        print(capacity.stdout, end='', flush=True)
    cold = subprocess.run([binary, '--cold-states'], env={**env, 'PS2_HW_PIPELINE_LOG': '1'},
                          capture_output=True, text=True, timeout=120)
    if cold.returncode or 'Validation Error' in cold.stderr:
        raise RuntimeError(f'offscreen cold-state exit {cold.returncode}\n{cold.stderr}')
    print(cold.stdout, end='', flush=True)
    for key in ('0x00007802', '0x00017a35', '0x00037a35'):
        sites = re.findall(r'\[hw-pipeline\] site=(\w+).* key='+key+r' .* result=ok', cold.stderr)
        if sites != ['startup']:
            raise RuntimeError(f'{key}: expected one startup creation, observed {sites}\n{cold.stderr}')
    print('opaque and split-depth variants created only at startup', flush=True)
    for frame_range, expected in [('1,1', [('1', '17'), ('2', '18')]), ('2,2', [])]:
        run = subprocess.run([binary], env={**env, 'PS2_GPU_SCENE_AUDIT': frame_range},
                             capture_output=True, text=True, timeout=120)
        if run.returncode or 'Validation Error' in run.stderr:
            raise RuntimeError(f'offscreen CT16 consumer exit {run.returncode}\n{run.stderr}')
        consumed = re.findall(r'\[at1-native-ct16-consume\].* command=(\d+) generation=(\d+)', run.stderr)
        if consumed != expected:
            raise RuntimeError(f'frame gate {frame_range}: {consumed}, expected {expected}\n{run.stderr}')
        if expected:
            print(run.stdout, end='', flush=True)
            print(f'encode provenance: {consumed}; frame range excludes the second run', flush=True)


if __name__ == '__main__':
    main()
