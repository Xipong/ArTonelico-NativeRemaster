#!/usr/bin/env python3
"""Verify native alpha-failure color and depth against the independent pixel oracle."""
import os
from pathlib import Path
import subprocess

from native_renderer_build import build_painter
from vulkan_fixture import linux_run_env


def main():
    obj = Path(os.environ['AGENT_OBJ_DIR'])
    out = Path(os.environ['AGENT_OUT_DIR'])
    sdk = Path(os.environ['AT1_LINUX_VULKAN_ROOT'])
    library = (sdk / 'lib/libat1_vulkan.so').resolve(strict=True)
    wraps = ('at1VkEncoderBeginRenderPass', 'at1VkSubmit')
    binary = build_painter(obj / 'native-afail', Path(__file__).with_name('native_afail_vulkan.cpp'),
                           library, sdk / 'include', flags=('-O0', '-UNDEBUG'), wraps=wraps,
                           compile_timeout=150, link_timeout=90)

    env = linux_run_env(obj, obj / 'cache', drop_prefixes=('PS2_', 'AT1_'), software=True)
    image = out / 'native-afail.rgba-z32-f32'
    result = subprocess.run([binary, image], env=env, capture_output=True, text=True, timeout=120)
    if result.returncode or 'Validation Error' in result.stderr:
        raise RuntimeError(f'{image.name} exit {result.returncode}\n{result.stdout}{result.stderr}')
    print(result.stdout, end='', flush=True)
    print('PASS native integer AFAIL: RGBA8, R32Uint, and Depth32Float match the independent oracle')


if __name__ == '__main__':
    main()
