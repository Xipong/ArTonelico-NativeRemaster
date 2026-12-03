"""Locate and verify the direct HAL SDK for native GPU fixtures."""
from __future__ import annotations

import ctypes
import os
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
HEADERS = ROOT / 'native/hal/include'


def sdk_root():
    root = os.environ.get('AT1_LINUX_VULKAN_ROOT')
    return Path(root).resolve() if root else ROOT / 'build/hal-sdk'


def library_path():
    suffix = ('at1_vulkan_hal.dll' if os.name == 'nt' else
              'libat1_vulkan_hal.dylib' if sys.platform == 'darwin' else 'libat1_vulkan_hal.so')
    path = sdk_root() / 'lib' / suffix
    if not path.is_file():
        raise RuntimeError('Build the direct HAL fixture SDK first: '
                           f'python tools/build_vulkan_hal.py --sdk {sdk_root()}')
    library = ctypes.CDLL(str(path))
    if library.at1HalAbiVersion() != 3:
        raise RuntimeError('incompatible direct HAL fixture library')
    return path.resolve()
