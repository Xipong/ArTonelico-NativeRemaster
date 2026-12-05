import hashlib
from pathlib import Path
import shlex
import subprocess
import sys
import tarfile


trial, fork, build_config = map(Path, sys.argv[1:])
toolchain = Path('/home/lab/agent-work-main/toolchains/at1-rust-1.97.1')
crate = (toolchain / 'cargo/registry/cache/index.crates.io-1949cf8c6b5b557f'
         / 'wgpu-hal-30.0.2.crate')
crate_sha256 = 'a57452fe453658e141aafdb09de1028afa498805fab518238ddf372a518813ff'
upstream = '2b38d994b38dd001157d31fd3321111103a8dd80'
owner = 'wgpu-hal/src/vulkan/swapchain/native.rs'


def git(*args):
    return subprocess.check_output(['git', '-C', fork, *args], text=False)


if hashlib.sha256(crate.read_bytes()).hexdigest() != crate_sha256:
    raise RuntimeError('unexpected WGPU HAL archive checksum')

subprocess.run([
    '/home/xipong/.cache/puccinialin/rustup/toolchains/stable-x86_64-unknown-linux-gnu/bin/rustfmt',
    '--edition', '2021', fork / owner,
], check=True)
git('diff', 'HEAD', '--check')
if git('rev-parse', 'HEAD').decode().strip() == upstream:
    git('add', '--', owner)
    print(git('-c', 'user.name=Codex', '-c', 'user.email=codex@openai.com',
              'commit', '-m', 'Defer the Win32 acquire fence behind Vulkan GPU synchronization for QA').decode().strip())
revision = git('rev-parse', 'HEAD').decode().strip()
if git('rev-parse', 'HEAD^').decode().strip() != upstream:
    raise RuntimeError('trial fork does not extend the signed v30.0.2 release')
if git('diff', '--name-only', upstream, revision).decode().splitlines() != [owner]:
    raise RuntimeError('trial fork changes unexpected files')

build_config.mkdir()
with tarfile.open(crate, mode='r:gz') as archive:
    archive.extractall(build_config, filter='data')
path_crate = build_config / 'wgpu-hal-30.0.2'
copied_owner = path_crate / Path(owner).relative_to('wgpu-hal')
if copied_owner.read_bytes() != git('show', f'{upstream}:{owner}'):
    raise RuntimeError('registry and tagged sources disagree')
copied_owner.write_bytes(git('show', f'{revision}:{owner}'))
config = build_config / 'override.toml'
config.write_text(f'[patch.crates-io.wgpu-hal]\npath = "{path_crate}"\n')
wrapper = build_config / 'cargo'
wrapper.write_text('#!/bin/sh\nexec ' + shlex.join([str(toolchain / 'bin/cargo'), '--config', str(config)]) + ' "$@"\n')
wrapper.chmod(0o755)

# The Windows build uses --locked. A path patch retains the identical package
# graph and only removes registry provenance for the one checksum-verified crate.
lock = trial / 'native/hal/Cargo.lock'
contents = lock.read_text()
start = 'name = "wgpu-hal"\nversion = "30.0.2"\n'
before = (start + 'source = "registry+https://github.com/rust-lang/crates.io-index"\n'
          + f'checksum = "{crate_sha256}"\n')
if contents.count(before) != 1:
    raise RuntimeError('unexpected WGPU HAL lock entry')
lock.write_text(contents.replace(before, start))

print(f'WGPU HAL {revision} on signed tag {upstream}')
print(f'Trial Cargo frontend {wrapper}')
print(f'Trial Windows package source {trial}')
