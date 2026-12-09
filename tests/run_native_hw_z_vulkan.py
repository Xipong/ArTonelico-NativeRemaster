#!/usr/bin/env python3
"""Verify native integer and attachment depth against independent pixel oracles."""
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import re
import subprocess
import sys

from vulkan_test_support import G, R, ROOT, painter_sources


def main():
    field = sys.argv[1:] == ['--field']
    obj = Path(os.environ['AGENT_OBJ_DIR'])
    out = Path(os.environ['AGENT_OUT_DIR'])
    sdk = Path(os.environ['AT1_LINUX_VULKAN_ROOT'])
    library = (sdk / 'lib/libat1_vulkan.so').resolve(strict=True)
    engine = ROOT / 'upstream/runtime/engine'
    fixture = 'native_field_snapshot_vulkan.cpp' if field else 'native_hw_z_vulkan.cpp'
    sources = [ROOT / 'tests' / fixture, *[p for p in painter_sources(obj) if not field or p != G / 'hwdraw.cpp'], G / 'authored_painter.cpp',
               *(engine / f'{name}.cpp' for name in ('vulkan_scene', 'material_pipeline', 'texture_resource_manager',
                                                    'vulkan_effect', 'scene_renderer', 'hse_geometry'))]
    cxx = os.environ.get('CXX', 'clang++')
    flags = ['-std=c++20', '-O0', '-UNDEBUG', '-ffp-contract=off', '-ffunction-sections',
             '-fdata-sections', '-pthread', *['-I' + str(p) for p in
             (obj, G, R / 'src', R / 'include', ROOT / 'native', ROOT / 'tests', engine / 'include', sdk / 'include')]]

    def compile_one(source):
        target = obj / f'{source.stem}.o'
        subprocess.run([cxx, *flags, '-c', source, '-o', target], check=True, timeout=150)
        return target

    with ThreadPoolExecutor(3) as pool:
        objects = list(pool.map(compile_one, sources))
    binary = obj / 'native-hw-z'
    wraps = ('at1VkEncoderBeginRenderPass', 'at1VkSubmit')
    if field:
        wraps += ('at1VkDeviceHasOrderedFragmentInterlock', 'at1VkRenderPassDrawWithState',
                  'at1VkDeviceCreateTexture', 'at1VkEncoderCopyTextureToTexture',
                  'at1VkEncoderCopyTexturePair', 'at1VkEncoderCopyTextureTriple')
    subprocess.run([cxx, *objects, '-Wl,--gc-sections', *['-Wl,--wrap=' + name for name in wraps],
                    '-pthread', library, '-Wl,-rpath,' + str(library.parent), '-o', binary], check=True, timeout=90)
    env = {k: v for k, v in os.environ.items() if not k.startswith(('PS2_', 'AT1_'))}
    env.update(XDG_RUNTIME_DIR=str(obj), XDG_CACHE_HOME=str(obj / 'cache'),
               AT1_TEST_SOFTWARE_ADAPTER='1', PS2_TILE_THREAD='0', PS2_DECODE_CACHE='0')
    if field:
        regional = subprocess.run([binary, 'regional-depth'], env=env | {'AT1_RENDER_TAIL_TRACE': '1:1'},
                                  capture_output=True, text=True, timeout=120)
        if regional.returncode or 'Validation Error' in regional.stdout + regional.stderr:
            raise RuntimeError(f'regional depth exit {regional.returncode}\n{regional.stdout}{regional.stderr}')
        exports = re.findall(r'kind=scene-depth-export frame=1 a=1 b=(\d+)', regional.stderr)
        assert list(map(int, exports)) == [256, 128, 16, 2688], regional.stderr
        print(regional.stdout, end='', flush=True)
        for material in ('textured', 'varied', 'sparse'):
            images = []
            cases = [('grouped', []), ('separate', [])]
            if material == 'textured':
                cases += [('grouped', ['raw']), ('grouped', ['raster'])]
            for ordering, depth_source in cases:
                image = out / '-'.join([material, ordering, *depth_source])
                result = subprocess.run([binary, image, ordering, material, *depth_source], env=env,
                                        capture_output=True, text=True, timeout=120)
                if result.returncode or 'Validation Error' in result.stdout + result.stderr or '[gpu] graphics API: Vulkan' not in result.stdout + result.stderr:
                    raise RuntimeError(f'{material}/{ordering} exit {result.returncode}\n{result.stdout}{result.stderr}')
                print(result.stdout, end='', flush=True)
                images.append(image.read_bytes())
            assert all(image == images[0] for image in images), f'{material}: Field routes changed RGBA8/R32Uint/Depth32Float'
        return
    for seed in ('24-bit', 'saturated'):
        results = []
        for route in ('paired', 'sync'):
            image = out / f'authored-{seed}-{route}'
            result = subprocess.run([binary, image, route, seed],
                                    env=env | {'AT1_RENDER_TAIL_TRACE': '1:1'},
                                    capture_output=True, text=True, timeout=120)
            if result.returncode or 'Validation Error' in result.stdout + result.stderr or '[gpu] graphics API: Vulkan' not in result.stdout + result.stderr:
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
        if result.returncode or 'Validation Error' in result.stdout + result.stderr or '[gpu] graphics API: Vulkan' not in result.stdout + result.stderr:
            raise RuntimeError(f'cold World/{route} exit {result.returncode}\n{result.stdout}{result.stderr}')
        print(result.stdout, end='', flush=True)
        meshes.append(image.read_bytes())
    assert meshes[0] == meshes[1], 'geometry page offsets must render identical RGBA8/R32Uint/Depth32Float'
    for layout in ('32', '16s', '16', '24', '16-wide', '24-wide'):
        image = out / f'compare-{layout}'
        result = subprocess.run([binary, image, 'compare', layout], env=env | {'AT1_RENDER_TAIL_TRACE': '1:1'},
                                capture_output=True, text=True, timeout=120)
        if result.returncode or 'Validation Error' in result.stdout + result.stderr or '[gpu] graphics API: Vulkan' not in result.stdout + result.stderr:
            raise RuntimeError(f'{layout} exit {result.returncode}\n{result.stdout}{result.stderr}')
        if layout in ('16', '24'):
            # The off-grid author invalidates the attachment proof before the
            # final depth writer. The preceding narrow draws use the attachment.
            assert 'kind=scene-draw-calls frame=1 ' in result.stderr, 'missing source draw trace'
            copies = re.findall(r'kind=scene-exact-z-copy frame=1 a=(\d+)', result.stderr)
            assert sum(map(int, copies)) <= 1, f'{layout} repeated certified Z copies'
        print(result.stdout, end='', flush=True)


if __name__ == '__main__':
    main()
