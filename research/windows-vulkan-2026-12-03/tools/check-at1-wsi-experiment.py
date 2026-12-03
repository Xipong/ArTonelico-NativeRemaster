import json
import os
from pathlib import Path
import subprocess


base = Path('/home/lab/agent-work-main')
toolchain = base / 'toolchains/at1-rust-1.97.1'
clang = base / 'toolchains/clang-18.1.3/usr/lib/llvm-18/lib'
mingw = base / 'toolchains/llvm-mingw/llvm-mingw-20260616-ucrt-x86_64/include'
trial = base / 'tmp/at1-dec03-vulkan-acquire'
config = base / 'tmp/at1-dec03-vulkan-acquire-build-config'
isolated_home = config / 'check-cargo-home'
isolated_home.mkdir(exist_ok=True)
registry = isolated_home / 'registry'
if not registry.is_symlink():
    registry.symlink_to(toolchain / 'cargo/registry', target_is_directory=True)

with open(config / 'check.log', 'w', buffering=1) as log:
    env = {
        **os.environ,
        'CARGO_HOME': str(isolated_home),
        'RUSTC': str(toolchain / 'bin/rustc'),
        'LIBCLANG_PATH': str(clang),
        'LD_LIBRARY_PATH': str(clang),
        'BINDGEN_EXTRA_CLANG_ARGS': f'-ffreestanding -resource-dir {clang}/clang/18 -isystem {mingw}',
        'CARGO_ENCODED_RUSTFLAGS': '\x1f'.join([
            '--sysroot', str(toolchain / 'sysroot'), '-C',
            f'dlltool={toolchain}/mingw/usr/bin/x86_64-w64-mingw32-dlltool',
        ]),
    }
    manifest = str(trial / 'native/hal/Cargo.toml')
    info = subprocess.check_output([
        str(config / 'cargo'), 'metadata', '--format-version', '1',
        '--offline', '--locked', '--manifest-path', manifest,
        '--filter-platform', 'x86_64-pc-windows-gnu',
    ], env=env, text=True, stderr=log)
    packages = json.loads(info)['packages']
    hal = [p for p in packages if p['name'] == 'wgpu-hal']
    if len(hal) != 1 or hal[0]['manifest_path'] != str(config / 'wgpu-hal-30.0.2/Cargo.toml'):
        raise RuntimeError(f'unexpected patched crate resolution: {hal}')
    print(hal[0]['manifest_path'], file=log)
    subprocess.run([
        'nice', '-n', '12', str(config / 'cargo'), 'check', '--offline', '--locked',
        '--jobs', '1', '--manifest-path', manifest,
        '--target', 'x86_64-pc-windows-gnu', '--target-dir', str(config / 'check-target'),
    ], check=True, env=env, stdout=log, stderr=subprocess.STDOUT)
