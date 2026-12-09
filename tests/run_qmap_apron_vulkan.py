#!/usr/bin/env python3
"""Check ordinary field raster, depth, clear/scanout and authored source ownership on Vulkan."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess

from native_renderer_build import build_painter
from vulkan_fixture import library_path, linux_run_env, sdk_root

DEFAULT_CASES = (
    'stock-stream', 'world-qmap-motion', 'world-uv-motion', 'particle-motion', 'complete-motion',
    'actor-cel-motion', 'ordinary-actor-cel-motion', 'mirrored-particle-motion', 'dialogue-motion',
    'ordinary-dialogue-motion', 'center-clip', 'alpha-edge', 'depth-layers', 'ordinary-discrete',
    'ordinary-feedback',
)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    selection = parser.add_mutually_exclusive_group()
    for mode, cases, description in (
        ('complete-motion', ('complete-motion',), 'Exact seal, mixed-source midpoint and refusal'),
        ('world-motion', ('world-qmap-motion',), 'Resident Qmap resources and camera sampling'),
        ('particle-motion', ('particle-motion',), 'Resident particle transforms and dirty sampling'),
        ('mirrored-particle-motion', ('mirrored-particle-motion',), 'Mirrored particle pixels across unload'),
        ('dialogue-motion', ('dialogue-motion', 'ordinary-dialogue-motion'), 'Held dialogue, moving meshes and depth'),
        ('world-uv', ('world-uv-motion',), 'Resident HiP UV dependencies and source-state sampling'),
        ('world-uv-history', ('world-uv-history',), 'Retained UV values and recursive producers'),
        ('stock-stream', ('stock-stream',), '545 ordered draws, page uploads and exact color/depth'),
        ('ordinary-pixels', ('ordinary-discrete', 'ordinary-feedback'), 'Native primitives and framebuffer feedback'),
    ):
        selection.add_argument(f'--{mode}-only', dest='cases', action='store_const', const=cases, help=description)
    parser.set_defaults(cases=DEFAULT_CASES)
    args = parser.parse_args()
    obj = Path(os.environ['AGENT_OBJ_DIR'])
    wraps = ('at1VkEncoderBeginRenderPass', 'at1VkEncoderDispatch', 'at1VkSubmit',
             'at1VkDeviceCreateBuffer', 'at1VkUploadBuffer', 'at1VkEncoderSealUpload',
             'at1VkDeviceCreateTexture', 'at1VkDeviceCreateComputePipeline')
    binary = build_painter(obj / 'qmap-apron', Path(__file__).with_name('qmap_apron_vulkan.cpp'),
                           library_path(), sdk_root() / 'include', flags=('-O1', '-UNDEBUG', '-DAT1_NATIVE_VULKAN_WITH_RENDERER'), wraps=wraps)
    env = linux_run_env(obj, obj / 'cache', drop_prefixes=('PS2_',), software=True)

    def run_case(case):
        settings = {'AT1_MOTION_INGRESS_TRACE': '52601:52607'} if case == 'ordinary-actor-cel-motion' else {}
        if case == 'world-qmap-motion':
            settings = {'AT1_MOTION_INGRESS_TRACE': '69801:69856'}
        try:
            run = subprocess.run([binary, case], env=env | settings, capture_output=True, text=True, timeout=120)
        except subprocess.TimeoutExpired as error:
            def output(data):
                return data.decode(errors='replace') if isinstance(data, bytes) else data or ''
            raise RuntimeError(f'{case} timed out after 120 s\n{output(error.stdout)}\n{output(error.stderr)}') from error
        return case, run

    failures = []
    workers = min(2, max(1, int(os.environ.get('AT1_TEST_CASE_JOBS', '1'))))
    with ThreadPoolExecutor(max_workers=workers) as pool:
        for case, run in pool.map(run_case, args.cases):
            if run.returncode or 'Validation Error' in run.stderr:
                failures.append(f'offscreen ordinary field {case} exit {run.returncode}\n{run.stdout}{run.stderr}')
            else:
                assert '[gpu] graphics API: Vulkan' in run.stderr + run.stdout, run.stderr
                print(run.stdout, end='', flush=True)
    if failures:
        raise RuntimeError('\n'.join(failures))


if __name__ == '__main__':
    main()
