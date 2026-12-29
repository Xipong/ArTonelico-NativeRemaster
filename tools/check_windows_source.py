"""Check production C++ units with the pinned PLAYER compiler, without retail data."""
import argparse
import os
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory
import urllib.request

from ci_windows_runtime import DEPS, digest, sdk_paths, unpack

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'upstream/runtime'
CORE = Path(os.environ.get('PS2_RUNTIME_ROOT', RUNTIME / 'core')).resolve()
SOURCES = (
    CORE / 'runtime/src/iop/cpu.cpp',
    CORE / 'runtime/src/ipu/ipu.cpp',
    CORE / 'runtime/src/ee/kernel.cpp',
    CORE / 'runtime/src/ee/hw.cpp',
    CORE / 'runtime/src/ee/memory.cpp',
    CORE / 'runtime/src/dmac.cpp',
    CORE / 'runtime/src/iop/kernel.cpp',
    CORE / 'runtime/src/iop/hw.cpp',
    CORE / 'runtime/src/iop/spu2.cpp',
    CORE / 'runtime/src/iop/sio2.cpp',
    CORE / 'runtime/src/iop/card_filesystem.cpp',
    CORE / 'runtime/src/ee/vu0_micro.cpp',
    CORE / 'runtime/src/iop/io.cpp',
    CORE / 'runtime/src/iop/libs.cpp',
    CORE / 'runtime/src/iop/sif.cpp',
    CORE / 'runtime/src/iop/cdvd.cpp',
    CORE / 'runtime/src/iop/cdvdfsv.cpp',
    RUNTIME / 'runtime/src/render/gpu/hwdraw.cpp',
    *sorted((RUNTIME / 'runtime/src/render/gpu/scene').glob('*.cpp')),
    *sorted((RUNTIME / 'runtime/src/render/gpu/display').glob('*.cpp')),
    RUNTIME / 'runtime/src/render/renderer.cpp',
    *sorted((RUNTIME / 'runtime/src/render/source').glob('*.cpp')),
    RUNTIME / 'runtime/src/graphics_sync.cpp',
    RUNTIME / 'runtime/src/system.cpp',
    ROOT / 'native/at1_system_menu.cpp',
    ROOT / 'native/at1_ui_text.cpp',
    *sorted((ROOT / 'native/ui/text').glob('*.cpp')),
    *sorted((ROOT / 'native/input/desktop').glob('*.cpp')),
)


def pinned_compiler(sdk):
    url, sha = DEPS['llvm']
    compiler = sdk_paths(sdk)['cc']
    if not compiler.is_file():
        with TemporaryDirectory() as work:
            archive = Path(work) / 'llvm.zip'
            urllib.request.urlretrieve(url, archive)
            if digest(archive) != sha:
                raise ValueError('Windows compiler archive SHA-256 mismatch')
            unpack(archive, sdk / 'llvm')
    if not compiler.is_file():
        raise FileNotFoundError(compiler)
    return compiler


def check(compiler):
    subprocess.run([compiler, '--version'], check=True)
    includes = (RUNTIME / 'runtime/include', RUNTIME / 'runtime/src', RUNTIME / 'host',
                RUNTIME / 'engine/include', ROOT / 'native',
                CORE / 'engine/include', CORE / 'engine/vulkan/include', CORE / 'host',
                CORE / 'runtime/include', CORE / 'runtime/src', CORE / 'runtime/src/iop',
                CORE / 'runtime/src/ipu', CORE / 'runtime/src/render', CORE / 'runtime/src/render/gpu')
    flags = ['-std=c++20', '-ffp-contract=off', '-fsyntax-only',
             *(f'-I{path}' for path in includes)]
    for source in SOURCES:
        name = source.relative_to(ROOT) if source.is_relative_to(ROOT) else source
        print(f'Checking {name.as_posix()}', flush=True)
        subprocess.run([compiler, *flags, source], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument('--sdk', type=Path, help='Scratch or CI cache for the pinned Windows SDK')
    source.add_argument('--compiler', help='Use an already installed compiler for a manual check')
    source.add_argument('--sdk-key', action='store_true', help='Print the pinned compiler archive key')
    args = parser.parse_args()
    if args.sdk_key:
        print(DEPS['llvm'][1])
    else:
        check(pinned_compiler(args.sdk.resolve()) if args.sdk else args.compiler)


if __name__ == '__main__':
    main()
