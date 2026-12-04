"""Locate and verify the Vulkan renderer SDK for native GPU fixtures."""
from __future__ import annotations

import os
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
HEADERS = ROOT / 'upstream/runtime/engine/vulkan/include'

def sdk_root():
    root = os.environ.get('AT1_LINUX_VULKAN_ROOT')
    return Path(root).resolve() if root else ROOT / 'build/vulkan-sdk'

def library_path():
    suffix = ('at1_vulkan.dll' if os.name == 'nt' else
              'libat1_vulkan.dylib' if sys.platform == 'darwin' else 'libat1_vulkan.so')
    path = sdk_root() / 'lib' / suffix
    if not path.is_file():
        raise RuntimeError('Build the Vulkan renderer fixture SDK first: '
                           f'python tools/build_vulkan.py --sdk {sdk_root()}')
    return path.resolve()
