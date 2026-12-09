"""Shared shader sources and Vulkan renderer fixture SDK discovery."""
from pathlib import Path
import hashlib
import os
import sys
from native_renderer_sources import painter_boundary, scene_sources

ROOT = Path(__file__).resolve().parents[1]
R = ROOT / 'upstream/runtime/runtime'
G = R / 'src/render/gpu'

sys.path.insert(0, str(ROOT / 'tools'))
from windows_toolchain import DEFAULT_CXX as COMPILER, SDK_ROOT, powershell_command, require_compiler, windows_env
from windows_toolchain import winpath as _winpath

VULKAN = Path(os.environ.get('AT1_VULKAN_ROOT', SDK_ROOT / 'ps2-native-deps/windows-x64/at1-vulkan')).expanduser().resolve()


def require_windows_fixture() -> str:
    """Validate only when a Windows lane runs; Linux imports need no Windows SDK."""
    require_compiler(COMPILER)
    for name in ('include/at1/vulkan.h', 'lib/at1_vulkan.dll', 'lib/libat1_vulkan.dll.a'):
        if not (VULKAN / name).is_file():
            raise RuntimeError(f'Windows Vulkan fixture SDK is missing {name} in {VULKAN}; '
                               'set AT1_VULKAN_ROOT to a Windows SDK built by tools/build_vulkan.py')
    return powershell_command()


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def winpath(path):
    return _winpath(path).replace('\\', '/')


def painter_sources(obj):
    sources = [painter_boundary(ROOT, obj), *scene_sources(ROOT), G / 'at1_hd_textures.cpp']
    sources += [R.parent/'engine'/name for name in ('visual_scene.cpp',)]
    return sources
