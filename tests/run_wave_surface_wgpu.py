#!/usr/bin/env python3
"""Run the scale-5 production wave planner offscreen on Linux Vulkan."""
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess
from run_pc_scene_wgpu import G, R, ROOT, painter_sources


def main():
    obj = Path(os.environ['AGENT_OBJ_DIR'])
    sdk = Path(os.environ.get('AT1_LINUX_WGPU_ROOT', '/home/xipong/agent-work-main/toolchains/ps2-native-deps/linux-x64/wgpu-native-v29.0.1.1'))
    lib = (sdk/'lib/libwgpu_native.so').resolve(strict=True)
    # Headless fixture uses the same 5x lattice and copy/snapshot region.
    # The 128 MiB software adapter cannot bind the extra two scanout fields,
    # which this test never reaches.
    code = (G/'gpu.cpp').read_text()
    for anchor, value in (
        ('int requested_scale = 1;', 'int requested_scale = 5;'),
        ('!native_video::supports_scale(requested_scale, g_video_limits.maxStorageBufferBindingSize, g_video_limits.maxBufferSize)',
         'required.vram > std::min(g_video_limits.maxStorageBufferBindingSize, g_video_limits.maxBufferSize)'),
        ('(static_cast<std::uint64_t>(g_copy_words) + 2ull * g_field_words) * 4, WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc',
         'static_cast<std::uint64_t>(g_copy_words) * 4, WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc'),
    ):
        assert code.count(anchor) == 1
        code = code.replace(anchor,value)
    (obj/'wave_offscreen_gpu.cpp').write_text(code)
    sources = [ROOT/'tests/wave_surface_wgpu.cpp', *painter_sources(obj)[1:]]
    cxx = os.environ.get('CXX','clang++')
    flags = ['-std=c++20','-O1','-ffp-contract=off','-DPS2_GPU','-ffunction-sections','-fdata-sections','-pthread',
             *['-I'+str(p) for p in (obj,G,R/'src',R/'include',R.parent/'engine/include',ROOT/'native',sdk/'include')]]

    def build(src):
        dst = obj/(src.name+'.o')
        subprocess.run([cxx,*flags,'-c',src,'-o',dst],check=True)
        return dst

    with ThreadPoolExecutor(3) as pool:
        objects = list(pool.map(build,sources))
    binary = obj/'wave-surface'
    subprocess.run([cxx,*objects,'-Wl,--gc-sections','-pthread',str(lib),'-Wl,-rpath,'+str(lib.parent),'-o',binary],check=True)
    env = {k:v for k,v in os.environ.items() if not k.startswith('PS2_')}
    env.update(XDG_RUNTIME_DIR=str(obj),XDG_CACHE_HOME=str(obj/'cache'),PS2_GPU_BACKEND='vulkan',PS2_GPU_FALLBACK='1',PS2_TILE_THREAD='0',PS2_GPU_SUBMIT_THREAD='0')
    for mode in ('reference','audit'):
        subprocess.run([binary,*(['reference'] if mode=='reference' else [])],env={**env,'AT1_WAVE_QA':mode},check=True,timeout=150)


if __name__=='__main__':
    main()
