#!/usr/bin/env python3
"""Build just the Linux/WSL eerecomp target and print its absolute path.

From the persistent project checkout, use the result as
    translator=$(python3 tools/build_local_translator.py --ninja /path/to/linux/ninja)
and pass ``--translator "$translator"`` to the Windows build driver. The input
may be a temporary Git checkout (``--runtime /path/to/checkout/upstream/runtime``).
The separate Linux cache defaults to ``build/local-translator`` next to this
script's project. If invoking a temporary copy of this script, pass a persistent
``--cache-dir`` outside the temporary run. Remove that cache only when neither
builders nor consumers are using it.
"""
from __future__ import annotations

import argparse
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

from build_workspace import Workspace, default_jobs, sync_tree


PROJECT = Path(__file__).resolve().parents[1]


def executable(name: str, option: str) -> Path:
    path = shutil.which(name)
    if path is None:
        raise ValueError(f'executable not found for {option}: {name}')
    # Keep the invocation name: clang++ symlinks to clang can select C++ mode
    # by argv[0]. Hash the actual file in the workspace identity below.
    return Path(path).absolute()


def sha256(path: Path) -> str:
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def tool_identity(path: Path) -> dict:
    return {'path': str(path), 'resolved': str(path.resolve()), 'sha256': sha256(path)}


def compiler_identity(cxx: Path) -> dict:
    version = subprocess.check_output([cxx, '--version'], text=True).strip()
    # The local clang++ may be a shell shim that sets up the SDK. Keep its
    # identity and also hash the driver it reports, when it has a real path.
    driver = Path(subprocess.check_output([cxx, '-print-prog-name=clang++'], text=True).strip())
    return {'launcher': tool_identity(cxx), 'version': version,
            'driver': tool_identity(driver) if driver.is_absolute() and driver.is_file() else None}


def source_files(runtime: Path) -> list[str]:
    # CMake configures the existing runtime graph even when building only
    # eerecomp. Respect Git ignores rather than copying SDKs/game/build data.
    raw = subprocess.check_output(['git', '-C', str(runtime), 'ls-files', '-z',
                                   '--cached', '--others', '--exclude-standard', '--', '.'])
    names = [os.fsdecode(name) for name in raw.split(b'\0') if name]
    if 'core' in names and (runtime / 'core').is_dir():
        # Include the resolved gitlink and verify its pinned source inventory.
        from source_tree_binding import capture
        return list(capture(runtime)['files'])
    return [name for name in names if os.path.lexists(runtime / name)]


def publish_translator(binary: Path, root: Path) -> Path:
    if not binary.is_file() or not os.access(binary, os.X_OK):
        raise ValueError(f'build did not produce an executable: {binary}')
    digest = sha256(binary)
    published = root / digest / 'eerecomp'
    if os.path.lexists(published):
        if (not published.is_symlink() and published.is_file() and os.access(published, os.X_OK)
                and sha256(published) == digest):
            return published
        raise ValueError(f'damaged published translator; remove it when unused: {published}')
    # Do not expose Ninja's mutable link output: another checkout may build
    # after the workspace lock is released but before this caller runs it.
    published.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=published.parent) as staging:
        temporary = Path(staging) / binary.name
        shutil.copy2(binary, temporary)
        temporary.chmod(temporary.stat().st_mode & 0o555)
        os.replace(temporary, published)
    return published


def build(args: argparse.Namespace) -> Path:
    runtime, cache = args.runtime.resolve(), args.cache_dir.resolve()
    if not (runtime / 'CMakeLists.txt').is_file():
        raise ValueError(f'missing runtime CMakeLists.txt: {runtime}')
    if cache.is_relative_to(runtime):
        raise ValueError('the translator cache must be outside the runtime source tree')
    run_dir = os.environ.get('AGENT_RUN_DIR')
    if run_dir and cache.is_relative_to(Path(run_dir).resolve()):
        raise ValueError('the translator cache must be outside AGENT_RUN_DIR; set --cache-dir')

    cxx = executable(args.cxx, '--cxx')
    cmake = executable(args.cmake, '--cmake')
    ninja = executable(args.ninja, '--ninja')
    jobs = default_jobs(args.jobs)
    identity = {
        'driver': 'linux-eerecomp-v2', 'configuration': 'Ninja;Release;eerecomp',
        'compiler': compiler_identity(cxx), 'cmake': tool_identity(cmake), 'ninja': tool_identity(ninja),
        'environment': {name: os.environ.get(name) for name in (
            'CXXFLAGS', 'LDFLAGS', 'CPATH', 'CPLUS_INCLUDE_PATH', 'LIBRARY_PATH',
            'COMPILER_PATH', 'GCC_EXEC_PREFIX', 'LD_LIBRARY_PATH')},
    }
    with Workspace(cache, identity) as ws:
        synced = sync_tree(runtime, ws.source, names=source_files(runtime))
        print(f'[local-translator] {ws.root} ({"warm" if ws.reused else "cold"}), '
              f'jobs={jobs}, source={synced}', file=sys.stderr, flush=True)
        if not ws.reused or not (ws.build / 'CMakeCache.txt').is_file():
            subprocess.run([cmake, '-S', ws.source, '-B', ws.build, '-G', 'Ninja',
                            '-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_TOOLCHAIN_FILE=',
                            '-DPS2_GENERATED=', '-DPS2_TRANSLATOR_ONLY=ON', f'-DCMAKE_CXX_COMPILER={cxx}',
                            f'-DCMAKE_MAKE_PROGRAM={ninja}'], check=True, stdout=sys.stderr)
        subprocess.run([cmake, '--build', ws.build, '--target', 'eerecomp', '--parallel', str(jobs)],
                       check=True, stdout=sys.stderr)
        return publish_translator(ws.build / 'eerecomp', ws.root / 'executables')


def main() -> int:
    parser = argparse.ArgumentParser(description='Build the cached Linux/WSL eerecomp target and print its path.')
    parser.add_argument('--runtime', type=Path, default=PROJECT / 'upstream/runtime',
                        help='runtime directory in a Git checkout (default: upstream/runtime)')
    parser.add_argument('--cache-dir', type=Path, default=PROJECT / 'build/local-translator',
                        help='persistent Linux cache (default: project build/local-translator)')
    parser.add_argument('--cxx', default='clang++', help='existing clang++ command or path')
    parser.add_argument('--cmake', default='cmake', help='existing Linux CMake command or path')
    parser.add_argument('--ninja', default='ninja', help='existing Linux Ninja command or path')
    parser.add_argument('--jobs', type=int, help='parallel jobs (default: automatic)')
    args = parser.parse_args()
    if sys.platform != 'linux':
        parser.error('run this helper with Linux Python (including WSL)')
    try:
        path = build(args)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        print(f'[local-translator] {error}', file=sys.stderr)
        return 1
    print(path)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
