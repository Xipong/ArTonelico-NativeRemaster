#!/usr/bin/env python3
"""Compare native integer snapshot and attachment-depth routes on headless Vulkan."""
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess
import sys

from vulkan_test_support import G, R, ROOT, painter_sources


def main():
    field = sys.argv[1:] == ['--field']
    obj = Path(os.environ['AGENT_OBJ_DIR'])
    out = Path(os.environ['AGENT_OUT_DIR'])
    sdk = Path(os.environ['AT1_LINUX_VULKAN_ROOT'])
    library = (sdk / 'lib/libat1_vulkan_hal.so').resolve(strict=True)
    engine = ROOT / 'upstream/runtime/engine'
    fixture = 'native_field_snapshot_wgpu.cpp' if field else 'native_hw_z_wgpu.cpp'
    sources = [ROOT / 'tests' / fixture, *painter_sources(obj), G / 'authored_painter.cpp',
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
    binary = obj / 'native-hw-z'
    wraps = ('at1HalEncoderBeginRenderPass', 'at1HalSubmit')
    subprocess.run([cxx, *objects, '-Wl,--gc-sections', *['-Wl,--wrap=' + name for name in wraps],
                    '-pthread', library, '-Wl,-rpath,' + str(library.parent), '-o', binary], check=True, timeout=90)
    env = {k: v for k, v in os.environ.items() if not k.startswith(('PS2_', 'AT1_'))}
    env.update(XDG_RUNTIME_DIR=str(obj), XDG_CACHE_HOME=str(obj / 'cache'), PS2_GPU_BACKEND='vulkan',
               AT1_TEST_SOFTWARE_ADAPTER='1', PS2_TILE_THREAD='0', PS2_GPU_SUBMIT_THREAD='0', PS2_DECODE_CACHE='0')
    if field:
        for material in ('textured', 'varied'):
            results = []
            for route in ('serial', 'snapshot', 'direct'):
                image = out / f'{material}-{route}'
                settings = {'AT1_FIELD_SNAPSHOT_SERIAL_QA': '1'} if route == 'serial' else {}
                if route == 'snapshot':
                    settings['AT1_FIELD_SNAPSHOT_RESOLVE_QA'] = '1'
                result = subprocess.run([binary, image, route, material], env=env | settings,
                                        capture_output=True, text=True, timeout=120)
                if result.returncode or 'Validation Error' in result.stderr or 'on Vulkan' not in result.stdout + result.stderr:
                    raise RuntimeError(f'{material} {route} exit {result.returncode}\n{result.stdout}{result.stderr}')
                print(result.stdout, end='', flush=True)
                results.append(image.read_bytes())
            assert all(result == results[0] for result in results[1:]), f'{material}: RGBA8/R32Uint/Depth32Float must match bitwise'
        sparse = []
        for route in ('serial', 'snapshot'):
            image = out / f'sparse-{route}'
            result = subprocess.run([binary, image, route, 'sparse'],
                                    env=env | {'AT1_NATIVE_SNAPSHOT_COMPARE_QA': '1'},
                                    capture_output=True, text=True, timeout=120)
            if result.returncode or 'Validation Error' in result.stderr or 'on Vulkan' not in result.stdout + result.stderr:
                raise RuntimeError(f'sparse {route} exit {result.returncode}\n{result.stdout}{result.stderr}')
            print(result.stdout, end='', flush=True)
            sparse.append(image.read_bytes())
        assert sparse[0] == sparse[1], 'sparse frontier RGBA8/R32Uint/Depth32Float must match bitwise'
        return
    for seed in ('24-bit', 'saturated'):
        results = []
        for route in ('paired', 'sync'):
            image = out / f'authored-{seed}-{route}'
            result = subprocess.run([binary, image, route, seed],
                                    env=env | {'AT1_RENDER_TAIL_TRACE': '1:1'},
                                    capture_output=True, text=True, timeout=120)
            if result.returncode or 'Validation Error' in result.stderr or 'on Vulkan' not in result.stdout + result.stderr:
                raise RuntimeError(f'authored/{seed}/{route} exit {result.returncode}\n{result.stdout}{result.stderr}')
            print(result.stdout, end='', flush=True)
            for line in result.stderr.splitlines():
                if 'kind=scene-authored-depth-' in line or 'kind=scene-world-effect-pass-share' in line:
                    print(f'{seed}/{route} {line}', flush=True)
            results.append(image.read_bytes())
        assert results[0] == results[1], f'{seed}: paired attachment and reconciled authored depth differ'
    meshes = []
    for route in ('paired', 'sync'):
        image = out / f'cold-world-{route}'
        result = subprocess.run([binary, image, route, 'mesh-only'], env=env,
                                capture_output=True, text=True, timeout=120)
        if result.returncode or 'Validation Error' in result.stderr or 'on Vulkan' not in result.stdout + result.stderr:
            raise RuntimeError(f'cold World/{route} exit {result.returncode}\n{result.stdout}{result.stderr}')
        print(result.stdout, end='', flush=True)
        meshes.append(image.read_bytes())
    assert meshes[0] == meshes[1], 'batched and first-use meshes must render identical RGBA8/R32Uint/Depth32Float'
    for layout in ('32', '16s'):
        results = []
        for authored in ('snapshot', 'in-place'):
            for route in ('snapshot', 'attachment'):
                image = out / f'{layout}-{authored}-{route}'
                settings = {'AT1_NATIVE_SNAPSHOT_COMPARE_QA': '1'} if route == 'snapshot' else {}
                if authored == 'snapshot':
                    settings['AT1_AUTHORED_DEPTH_SNAPSHOT_QA'] = '1'
                result = subprocess.run([binary, image, route, layout, authored], env=env | settings,
                                        capture_output=True, text=True, timeout=120)
                if result.returncode or 'Validation Error' in result.stderr or 'on Vulkan' not in result.stdout + result.stderr:
                    raise RuntimeError(f'{layout}/{authored}/{route} exit {result.returncode}\n{result.stdout}{result.stderr}')
                print(result.stdout, end='', flush=True)
                results.append(image.read_bytes())
        assert all(result == results[0] for result in results[1:]), 'RGBA8/R32Uint/Depth32Float must match bitwise'



if __name__ == '__main__':
    main()
