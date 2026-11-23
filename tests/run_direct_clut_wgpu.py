#!/usr/bin/env python3
"""Paired direct-color CLUT submission and raw-pixel check, offscreen Linux Vulkan."""
from pathlib import Path
import os
import subprocess
from run_pc_scene_wgpu import ROOT, R, G, painter_sources


def main():
    obj = Path(os.environ['AGENT_OBJ_DIR'])
    sdk = Path(os.environ.get('AT1_LINUX_WGPU_ROOT', '/home/xipong/agent-work-main/toolchains/ps2-native-deps/linux-x64/wgpu-native-v29.0.1.1'))
    library = sdk / 'lib/libwgpu_native.so'
    exe = obj / 'direct-clut'
    engine = R.parent / 'engine'
    sources = [*painter_sources(obj), G/'authored_painter.cpp',
               *(engine/name for name in ('wgpu_scene.cpp', 'wgpu_effect.cpp', 'hse_geometry.cpp'))]
    command = [os.environ.get('CXX','clang++'), '-std=c++20','-O1','-ffp-contract=off','-DPS2_GPU',
               '-ffunction-sections','-fdata-sections','-Wl,--gc-sections','-pthread',
               *['-I'+str(p) for p in (R/'src',R/'include',engine/'include',ROOT/'native',sdk/'include')],
               *map(str,sources), str(library), '-Wl,-rpath,'+str(library.parent), '-o',str(exe)]
    subprocess.run(command, check=True, timeout=240)
    env = {k:v for k,v in os.environ.items() if not k.startswith('PS2_')}
    env.update(XDG_RUNTIME_DIR=str(obj), XDG_CACHE_HOME=str(obj/'cache'), PS2_GPU_BACKEND='vulkan',
               PS2_GPU_FALLBACK='1', PS2_TILE_THREAD='0', PS2_GPU_SUBMIT_THREAD='0', PS2_SCALE='1')
    subprocess.run([str(exe),'--direct-clut','100',str(obj/'unused')],env=env,check=True,timeout=200)


if __name__ == '__main__':
    main()
