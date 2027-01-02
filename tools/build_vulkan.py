#!/usr/bin/env python3
"""Build the game's native Vulkan 1.3+ renderer from the checked-in Cargo.lock.

The optional SDK layout is for standalone GPU fixtures. It contains the same
library and declarations as PLAYER; it never downloads a graphics implementation.
"""
from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager
import hashlib
import json
import os
from pathlib import Path
import runpy
import shutil
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
CRATE = 'upstream/runtime/core/engine/vulkan'
# QA can load builders from multiple revisions in one process. Select the
# matching SOURCE inventory and Core tool, not a module cached on sys.path.
_engine = runpy.run_path(str(ROOT / 'tools/native_sources.py'))['engine_tool']('tkte_vulkan')
sync_tree = runpy.run_path(str(ROOT / 'tools/build_workspace.py'))['sync_tree']
WINDOWS_TARGET = _engine.WINDOWS_TARGET
cache_lock = _engine.cache_lock


def shared_cache_dir(cache_root):
    # A stable staged crate (below), rather than a separate dependency graph
    # for each temporary checkout. Version the layout away from old caches.
    return Path(cache_root) / 'shared-v1'


def _project_paths(inputs):
    return {f'{CRATE}/{name}': digest for name, digest in inputs.items()}


def source_binding(project=ROOT):
    return _project_paths(_engine.source_binding(Path(project) / CRATE))


@contextmanager
def prepare_player(*, jobs, **options):
    """Overlap Cargo with the single native generator. Join before CMake or workspace cleanup."""
    def compile_archive():
        start = time.monotonic()
        library = build(target=WINDOWS_TARGET, jobs=max(1, jobs - 1), **options)
        return library, round(time.monotonic() - start, 3)

    if jobs == 1:
        result = compile_archive()
        yield lambda: result
    else:
        with ThreadPoolExecutor(max_workers=1) as pool:
            yield pool.submit(compile_archive).result


def windows_sdk_env(env, root, linker, cargo):
    """Use optional host tools from the selected SDK only in the Cargo child."""
    root = Path(root).resolve()
    rust = root / 'at1-rust-1.97.1'
    shaders = root / 'at1-offline-shader-tools'
    if (not cargo and not env.get('CARGO') and (rust / 'bin/cargo.exe').is_file()
            and (rust / 'bin/rustc.exe').is_file()):
        env['CARGO'] = str(rust / 'bin/cargo.exe')
        env.setdefault('RUSTC', str(rust / 'bin/rustc.exe'))
        env.setdefault('CARGO_HOME', str(rust / 'cargo'))
        # LLVM's gcc alias disables rustc's bundled MinGW lookup but lacks libgcc.
        paths = [str(rust / 'bin')]
        if linker:
            paths.append(str(Path(linker).absolute().parent))
            mingw = _engine.mingw_runtime(rust)
            if (mingw / 'libgcc.a').is_file():
                previous = env.get('LIBRARY_PATH')
                env['LIBRARY_PATH'] = os.pathsep.join([previous, str(mingw)]) if previous else str(mingw)
        env['PATH'] = os.pathsep.join([*paths, env.get('PATH', '')])
    if (rust / 'libclang/libclang.dll').is_file():
        env.setdefault('LIBCLANG_PATH', str(rust / 'libclang'))
    if not env.get('VULKAN_SDK'):
        for key, name in (('AT1_GLSLANG', 'glslangValidator.exe'), ('AT1_SPIRV_VAL', 'spirv-val.exe')):
            if (shaders / name).is_file():
                env.setdefault(key, str(shaders / name))


def build(*, project=ROOT, target=None, target_dir=None, sdk=None, linker=None, sdk_root=None,
          cargo=None, jobs=None, dlltool=None):
    project = Path(project).resolve()
    target_dir = Path(target_dir or project / 'build/vulkan-target').absolute()
    env = os.environ.copy()
    if os.name == 'nt' and sdk_root is not None:
        windows_sdk_env(env, sdk_root, linker, cargo)
    # Stable paths across checkouts keep bindgen dependencies reusable. Keep
    # staged inputs outside Cargo's outputs to avoid stale shader registries.
    staged = target_dir / 'crate-source' / CRATE

    def stage(crate, names):
        sync_tree(crate, staged, names=names)
        return staged

    def fixture(library, inputs, library_sha):
        root = Path(sdk).resolve()
        sync_tree(staged / 'include', root / 'include')
        (root / 'lib').mkdir(exist_ok=True)
        fixture_libraries = {}
        for name in (library.name, 'at1_vulkan.dll', 'libat1_vulkan.dll.a',
                     'libat1_vulkan.so', 'libat1_vulkan.dylib'):
            source = library.parent / name
            if source.is_file():
                destination = root / 'lib' / name
                shutil.copy2(source, destination)
                with destination.open('rb') as stream:
                    fixture_libraries[name] = hashlib.file_digest(stream, 'sha256').hexdigest()
        if fixture_libraries.get(library.name) != library_sha:
            raise ValueError('Vulkan fixture archive changed during publication')
        record = {'implementation': 'at1-vulkan', 'target': target,
                  'cargo_lock_sha256': inputs['Cargo.lock'],
                  'library_sha256': library_sha, 'fixture_libraries': fixture_libraries,
                  'sources': _project_paths(inputs)}
        (root / 'build-receipt.json').write_text(json.dumps(record, indent=2) + '\n')
        return root / 'lib' / library.name

    return _engine.build(project / CRATE, target_dir, stage=stage, target=target, jobs=jobs, env=env,
                         cargo=cargo, linker=linker, dlltool=dlltool or env.get('AT1_VK_DLLTOOL'),
                         fixture=fixture if sdk is not None else None)


def fixture_library_digest(sdk, name, receipt):
    """Check the SDK archive and the loaded shared library when its digest is available."""
    directory = Path(sdk) / 'lib'
    archive_name = _engine.archive_name(receipt.get('target'))
    with (directory / archive_name).open('rb') as stream:
        if hashlib.file_digest(stream, 'sha256').hexdigest() != receipt['library_sha256']:
            raise ValueError(f'Vulkan archive does not match the build receipt in {sdk}')
    with (directory / name).open('rb') as stream:
        digest = hashlib.file_digest(stream, 'sha256').hexdigest()
    if 'fixture_libraries' in receipt and receipt['fixture_libraries'].get(name) != digest:
        raise ValueError(f'{name} does not match the build receipt in {sdk}')
    return digest


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--project', type=Path, default=ROOT)
    p.add_argument('--target')
    p.add_argument('--target-dir', type=Path)
    output = p.add_mutually_exclusive_group()
    output.add_argument('--sdk', type=Path)
    output.add_argument('--copy-to', type=Path, help='publish an independent archive for a local CMake graph')
    if os.name == 'nt':
        from windows_toolchain import SDK_ROOT
        p.add_argument('--sdk-root', type=Path, default=SDK_ROOT, help='Windows host tools, not fixture output')
    p.add_argument('--linker', type=Path)
    p.add_argument('--cargo')
    p.add_argument('--dlltool', type=Path, help='host llvm-dlltool or MinGW dlltool for Windows imports')
    p.add_argument('--jobs', type=int)
    args = vars(p.parse_args())
    destination = args.pop('copy_to')
    archive = build(**args)
    if destination is not None:
        # A shared Cargo cache may already be rebuilding another checkout.
        # Copy only the immutable snapshot and atomically replace the local output.
        destination.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=destination.parent) as temp:
            staged = Path(temp) / archive.name
            shutil.copyfile(archive, staged)
            staged.replace(destination)
    print(archive)


if __name__ == '__main__':
    main()