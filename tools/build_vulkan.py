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
from importlib.util import module_from_spec, spec_from_file_location
import json
import os
from pathlib import Path
import shutil
import shlex
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
WINDOWS_TARGET = 'x86_64-pc-windows-gnu'


def shared_cache_dir(cache_root):
    # A stable staged crate (below), rather than a separate dependency graph
    # for each temporary checkout. Version the layout away from old caches.
    return Path(cache_root) / 'shared-v1'


def source_binding(project=ROOT):
    project = Path(project).resolve()
    files = {}
    for path in sorted((project / 'upstream/runtime/core/engine/vulkan').rglob('*')):
        if path.is_file() and 'target' not in path.relative_to(project).parts:
            files[path.relative_to(project).as_posix()] = hashlib.sha256(path.read_bytes()).hexdigest()
    return files


@contextmanager
def cache_lock(target_dir):
    target_dir.mkdir(parents=True, exist_ok=True)
    with (target_dir / '.at1-build.lock').open('a+b') as lock:
        if os.name == 'nt':
            import msvcrt
            if lock.seek(0, os.SEEK_END) == 0:
                lock.write(b'\0')
                lock.flush()
            while True:
                lock.seek(0)
                try:
                    msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
                    break
                except OSError as error:
                    if error.errno not in (13, 36):
                        raise
                    time.sleep(0.1)
        else:
            import fcntl
            fcntl.flock(lock, fcntl.LOCK_EX)
        yield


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
            mingw = rust / 'lib/rustlib' / WINDOWS_TARGET / 'lib/self-contained'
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
    target_dir = Path(target_dir or Path(project) / 'build/vulkan-target').resolve()
    # Cargo's own lock ends before the archive is copied. Hold this lock until
    # its immutable snapshot and receipt have been published for this checkout.
    with cache_lock(target_dir):
        return _build(project=project, target=target, target_dir=target_dir,
                      sdk=sdk, linker=linker, cargo=cargo, jobs=jobs, dlltool=dlltool, sdk_root=sdk_root)


def _build(*, project, target, target_dir, sdk, linker, cargo, jobs, dlltool, sdk_root):
    project = Path(project).resolve()
    inputs = source_binding(project)
    if 'upstream/runtime/core/engine/vulkan/Cargo.lock' not in inputs:
        raise RuntimeError('Vulkan renderer requires its checked-in Cargo.lock')
    target_dir = Path(target_dir or project / 'build/vulkan-target').resolve()
    # Cargo's path-crate fingerprint and bindgen's absolute header dependency
    # must refer to the same location across agent checkouts. Preserve mtimes
    # only for byte-identical inputs, remove deleted files, and verify both
    # sides. The target-directory lock covers staging as well as compilation.
    spec = spec_from_file_location('_at1_vulkan_workspace', Path(__file__).with_name('build_workspace.py'))
    workspace = module_from_spec(spec)
    spec.loader.exec_module(workspace)
    # Keep staged inputs outside Cargo's output tree. The mixed cache reused
    # an older build script and linked an incomplete shader registry.
    staged = target_dir / 'crate-source'
    cargo_target = target_dir / 'cargo'
    workspace.sync_tree(project / 'upstream/runtime/core/engine/vulkan', staged / 'upstream/runtime/core/engine/vulkan',
                        names=(name.removeprefix('upstream/runtime/core/engine/vulkan/') for name in inputs))
    if source_binding(staged) != inputs or source_binding(project) != inputs:
        raise RuntimeError('Vulkan sources changed during staging')
    manifest = staged / 'upstream/runtime/core/engine/vulkan/Cargo.toml'
    lock = manifest.with_name('Cargo.lock')
    env = os.environ.copy()
    if os.name == 'nt' and sdk_root is not None:
        windows_sdk_env(env, sdk_root, linker, cargo)
    cargo = str(cargo or env.get('CARGO', 'cargo'))
    if linker:
        if not target:
            raise ValueError('a Vulkan cross-linker requires an explicit Rust target')
        # LLVM multicall tools dispatch by argv[0]; do not resolve symlinks.
        linker = Path(os.path.abspath(linker))
        if sdk is not None:
            if os.name != 'nt' and linker.suffix.lower() == '.exe':
                raise ValueError('A Windows fixture DLL requires a host cross-linker, not Windows clang.exe with Linux paths')
            env['CARGO_TARGET_' + target.upper().replace('-', '_') + '_LINKER'] = str(linker)
    if target == WINDOWS_TARGET:
        # Production emits only a static archive: no target linker is invoked.
        # Import libraries still require a dlltool executable for the host OS.
        candidate = Path(dlltool or env.get('AT1_VK_DLLTOOL', '')) if (dlltool or env.get('AT1_VK_DLLTOOL')) else None
        if candidate is None and linker and (os.name == 'nt' or linker.suffix.lower() != '.exe'):
            adjacent = linker.with_name('llvm-dlltool' + linker.suffix)
            if adjacent.is_file():
                candidate = adjacent
        if candidate is None:
            found = shutil.which('x86_64-w64-mingw32-dlltool') or shutil.which('llvm-dlltool')
            candidate = Path(found) if found else None
        if candidate is not None:
            flags = env.get('CARGO_ENCODED_RUSTFLAGS', '')
            if not flags and env.get('RUSTFLAGS'):
                flags = '\x1f'.join(shlex.split(env['RUSTFLAGS']))
            env['CARGO_ENCODED_RUSTFLAGS'] = (flags + '\x1f' if flags else '') + '-C\x1fdlltool=' + os.path.abspath(candidate)
        clang_args = shlex.split(env.get('BINDGEN_EXTRA_CLANG_ARGS', ''))
        # Native bindgen skips the target when HOST == TARGET. Windows libclang
        # defaults to MSVC there, which makes the Vulkan enums signed.
        if not any(arg in ('-target', '--target') or arg.startswith('--target=') for arg in clang_args):
            clang_args.append('--target=' + target)
        if '-ffreestanding' not in clang_args:
            clang_args.append('-ffreestanding')
        if linker:
            toolchain = linker.parent.parent
            for relative in ('x86_64-w64-mingw32/include', 'generic-w64-mingw32/include', 'include'):
                include = toolchain / relative
                if (include / 'stdint.h').is_file() and (relative != 'include' or (include / 'crtdefs.h').is_file()):
                    clang_args += ['-isystem', include.as_posix()]
                    break
        env['BINDGEN_EXTRA_CLANG_ARGS'] = shlex.join(clang_args)
    operation = ['build'] if sdk is not None else ['rustc', '--lib', '--crate-type', 'staticlib']
    command = [cargo, *operation, '--manifest-path', str(manifest), '--locked',
               '--release', '--target-dir', str(cargo_target)]
    if sdk is not None:
        command.extend(['--features', 'shader-fixtures'])
    if target:
        command += ['--target', target]
    if jobs:
        command += ['--jobs', str(jobs)]
    subprocess.run(command, env=env, check=True, stdout=sys.stderr)
    if source_binding(project) != inputs or source_binding(staged) != inputs:
        raise RuntimeError('Vulkan sources changed during compilation; rebuild the current source')
    directory = cargo_target / target / 'release' if target else cargo_target / 'release'
    library = directory / ('at1_vulkan.lib' if target and 'msvc' in target
                           else 'libat1_vulkan.a')
    if not library.is_file():
        raise RuntimeError('Cargo did not produce the Vulkan renderer static library: ' + str(library))
    with library.open('rb') as stream:
        library_sha = hashlib.file_digest(stream, 'sha256').hexdigest()
    if sdk is not None:
        sdk = Path(sdk).resolve()
        sdk.mkdir(parents=True, exist_ok=True)
        workspace.sync_tree(staged / 'upstream/runtime/core/engine/vulkan/include', sdk / 'include')
        (sdk / 'lib').mkdir(exist_ok=True)
        fixture_libraries = {}
        for name in (library.name, 'at1_vulkan.dll', 'libat1_vulkan.dll.a',
                     'libat1_vulkan.so', 'libat1_vulkan.dylib'):
            source = directory / name
            if source.is_file():
                destination = sdk / 'lib' / name
                shutil.copy2(source, destination)
                with destination.open('rb') as stream:
                    fixture_libraries[name] = hashlib.file_digest(stream, 'sha256').hexdigest()
        record = {'implementation': 'at1-vulkan', 'target': target,
                  'cargo_lock_sha256': hashlib.sha256(lock.read_bytes()).hexdigest(),
                  'library_sha256': library_sha, 'fixture_libraries': fixture_libraries,
                  'sources': inputs}
        (sdk / 'build-receipt.json').write_text(json.dumps(record, indent=2) + '\n')
        return sdk / 'lib' / library.name

    # Different source checkouts may share the Cargo object cache. Preserve the
    # exact completed archive until the C++ link and receipt publication finish.
    artifact = target_dir / 'artifacts' / library_sha / library.name
    artifact.parent.mkdir(parents=True, exist_ok=True)
    if artifact.exists():
        with artifact.open('rb') as stream:
            if hashlib.file_digest(stream, 'sha256').hexdigest() != library_sha:
                raise RuntimeError('damaged immutable Vulkan archive: ' + str(artifact))
    else:
        with tempfile.NamedTemporaryFile(dir=artifact.parent, delete=False) as stream:
            temporary = Path(stream.name)
            with library.open('rb') as source:
                shutil.copyfileobj(source, stream)
        os.replace(temporary, artifact)
    return artifact


def fixture_library_digest(sdk, name, receipt):
    """Check the SDK archive and the loaded shared library when its digest is available."""
    directory = Path(sdk) / 'lib'
    archive_name = 'at1_vulkan.lib' if 'msvc' in (receipt.get('target') or '') else 'libat1_vulkan.a'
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
    p.add_argument('--sdk', type=Path)
    if os.name == 'nt':
        from windows_toolchain import SDK_ROOT
        p.add_argument('--sdk-root', type=Path, default=SDK_ROOT, help='Windows host tools, not fixture output')
    p.add_argument('--linker', type=Path)
    p.add_argument('--cargo')
    p.add_argument('--dlltool', type=Path, help='host llvm-dlltool or MinGW dlltool for Windows imports')
    p.add_argument('--jobs', type=int)
    print(build(**vars(p.parse_args())))


if __name__ == '__main__':
    main()
