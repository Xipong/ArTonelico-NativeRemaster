#!/usr/bin/env python3
"""Verify retained native source pixels, resize, cancellation and recovery on Vulkan."""
import os
from pathlib import Path
import subprocess
import sys
import time

from native_renderer_build import build_painter
from vulkan_fixture import linux_run_env


def main():
    obj = Path(os.environ['AGENT_OBJ_DIR'])
    obj.mkdir(parents=True, exist_ok=True)
    sdk = Path(os.environ['AT1_LINUX_VULKAN_ROOT'])
    library = (sdk / 'lib/libat1_vulkan.so').resolve(strict=True)
    wraps = ('at1VkEncoderBeginRenderPass', 'at1VkRenderPassDraw', 'at1VkRenderPassDrawWithState', 'at1VkSubmit',
             'at1VkEncoderCopyTextureToTexture', 'at1VkEncoderCopyTexturePair', 'at1VkEncoderCopyTextureTriple', 'at1VkEncoderCopyTextureToBuffer', 'at1VkDeviceCreateTexture',
             'at1VkTextureRelease')
    start = time.monotonic()
    print('[scene-texture-seal] compile/link started', file=sys.stderr, flush=True)
    binary = build_painter(obj / 'scene-texture-seal', Path(__file__).with_name('scene_texture_seal_vulkan.cpp'),
                           library, sdk / 'include', flags=('-O1', '-UNDEBUG'), wraps=wraps, compile_timeout=240)
    env = linux_run_env(obj, obj / 'cache', drop_prefixes=('PS2_',), software=True)
    built = time.monotonic()
    print(f'[scene-texture-seal] compile/link {built - start:.2f}s; Vulkan execution started',
          file=sys.stderr, flush=True)
    result = subprocess.run([binary], env=env, capture_output=True, text=True, timeout=120)
    if result.returncode or 'Validation Error' in result.stderr:
        raise RuntimeError(f'Vulkan native source exit {result.returncode}\n{result.stdout}{result.stderr}')
    print(result.stdout, end='', flush=True)
    print(f'[scene-texture-seal] compile/link {built - start:.2f}s; Vulkan {time.monotonic() - built:.2f}s',
          flush=True)


if __name__ == '__main__':
    main()
