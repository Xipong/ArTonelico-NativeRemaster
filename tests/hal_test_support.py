"""GPU fixtures use the same direct HAL implementation as PLAYER.

wgpu-py's Python descriptor conversion is reused by a few shader probes. Its
normal native-library loader is never imported: this module supplies an explicit
CFFI bridge to the project's HAL subset. Unsupported calls fail when invoked.
"""
from __future__ import annotations

import ctypes
import importlib
import os
from pathlib import Path
import sys
import types

ROOT = Path(__file__).resolve().parents[1]
HEADERS = ROOT / 'third_party/webgpu-headers/include'


class _HalFrontend:
    """Keep CPU reference helpers importable before a GPU SDK is requested."""
    def __getattr__(self, name):
        frontend = load_hal_wgpu() if name == 'gpu' else importlib.import_module('wgpu')
        return getattr(frontend, name)


hal_wgpu = _HalFrontend()


def sdk_root():
    root = os.environ.get('AT1_LINUX_WGPU_ROOT')
    return Path(root).resolve() if root else ROOT / 'build/hal-sdk'


def library_path():
    suffix = ('at1_wgpu_hal.dll' if os.name == 'nt' else
              'libat1_wgpu_hal.dylib' if sys.platform == 'darwin' else 'libat1_wgpu_hal.so')
    path = sdk_root() / 'lib' / suffix
    if not path.is_file():
        raise RuntimeError('Build the direct HAL fixture SDK first: '
                           f'python tools/build_wgpu_hal.py --sdk {sdk_root()}')
    library = ctypes.CDLL(str(path))
    if library.at1HalAbiVersion() != 1:
        raise RuntimeError('incompatible direct HAL fixture library')
    return path.resolve()


def load_hal_wgpu():
    """Load only wgpu-py's Python frontend, explicitly backed by our HAL ABI."""
    import wgpu
    from cffi import FFI

    module_name = 'wgpu.backends.wgpu_native._ffi'
    existing = sys.modules.get(module_name)
    if existing is not None:
        if not getattr(existing, '_at1_direct_hal', False):
            raise RuntimeError('a Core-backed Python backend was already loaded')
        return wgpu
    if wgpu.__version__ != '0.33.0':
        raise RuntimeError('HAL probes require the pinned wgpu-py 0.33.0 descriptor frontend')
    path = library_path()
    ffi = FFI()
    # This file is declarations only; using it does not load the package's DLL.
    declarations = Path(wgpu.__file__).parent / 'resources/combined_header.h'
    ffi.cdef(declarations.read_text())
    ffi.cdef('uint32_t at1HalAbiVersion(void);')
    raw = ffi.dlopen(str(path))
    if raw.at1HalAbiVersion() != 1:
        raise RuntimeError('incompatible direct HAL C ABI')

    class HalLibrary:
        def __dir__(self):
            return dir(raw)

        def __getattr__(self, name):
            try:
                function = getattr(raw, name)
                if name == 'wgpuCreateInstance':
                    def create_instance(*args):
                        instance = function(*args)
                        if instance == ffi.NULL:
                            raise RuntimeError('Direct HAL could not initialize the requested graphics API')
                        return instance
                    return create_instance
                if name in ('wgpuBufferGetMappedRange', 'wgpuBufferGetConstMappedRange'):
                    def mapped_range(*args):
                        pointer = function(*args)
                        if pointer == ffi.NULL:
                            raise RuntimeError('Direct HAL rejected the requested buffer mapping range')
                        return pointer
                    return mapped_range
                return function
            except AttributeError:
                if not name.startswith('wgpu'):
                    raise
                # wgpu-py eagerly takes references to APIs the game does not
                # use. Their presence here does not pretend to implement them.
                def unsupported(*args):
                    raise NotImplementedError('Direct HAL fixture does not implement ' + name)
                return unsupported

    bridge = types.ModuleType(module_name)
    bridge.ffi = ffi
    bridge.lib = HalLibrary()
    bridge.lib_path = str(path)
    bridge.lib_version_info = (29, 0, 1, 1)  # C declarations expected by wgpu-py.
    bridge._at1_direct_hal = True

    def check_version(version):
        if tuple(version) != bridge.lib_version_info:
            raise RuntimeError('Python descriptors disagree with the pinned HAL C declarations')

    bridge._check_expected_version = check_version
    sys.modules[module_name] = bridge
    try:
        importlib.import_module('wgpu.backends.wgpu_native')
    except Exception:
        sys.modules.pop(module_name, None)
        raise
    return wgpu
