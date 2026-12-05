import json
import os
from pathlib import Path
import re
import shutil
import subprocess


base = Path('/home/lab/agent-work-main')
config = base / 'tmp/at1-dec03-vulkan-acquire-build-config'
fork = base / 'tmp/at1-dec03-wgpu-fork'
project = base / 'tmp/at1-dec03-vulkan-acquire'
toolchain = base / 'toolchains/at1-rust-1.97.1'
scratch = config / 'candidate-pinned-hal'
scratch.mkdir(exist_ok=True)
revision = subprocess.check_output(['git', '-C', fork, 'rev-parse', 'HEAD'], text=True).strip()
future_url = 'https://github.com/Xipong/wgpu.git'
for path in ('build.rs', 'include', 'src'):
    original = project / 'native/hal' / path
    copied = scratch / path
    if original.is_dir():
        shutil.copytree(original, copied, dirs_exist_ok=True)
    else:
        shutil.copy2(original, copied)
shutil.copy2(project / 'native/hal/Cargo.lock', scratch / 'Cargo.lock')
manifest = scratch / 'Cargo.toml'
original = (project / 'native/hal/Cargo.toml').read_text()
new, n = re.subn(r'^(wgpu-hal|wgpu-types|naga) = \{',
                 fr'\1 = {{ git = "{future_url}", rev = "{revision}",', original,
                 flags=re.MULTILINE)
if n != 3:
    raise RuntimeError('HAL direct dependencies do not match the trial contract')
manifest.write_text(new)
env = {
    **os.environ,
    'CARGO_HOME': str(config / 'check-cargo-home'),
    'RUSTC': str(toolchain / 'bin/rustc'),
    'CARGO_NET_GIT_FETCH_WITH_CLI': 'true',
    'GIT_CONFIG_COUNT': '1',
    'GIT_CONFIG_KEY_0': f'url.{fork.as_uri()}.insteadOf',
    'GIT_CONFIG_VALUE_0': future_url,
}
args = [str(toolchain / 'bin/cargo'), 'metadata', '--format-version', '1',
        '--manifest-path', str(manifest), '--filter-platform', 'x86_64-pc-windows-gnu']
with (config / 'pin.log').open('w', buffering=1) as log:
    result = subprocess.run(args, env=env, text=True, check=True, stdout=subprocess.PIPE, stderr=log)
    packages = json.loads(result.stdout)['packages']
    upstream = ['naga', 'naga-types', 'wgpu-hal', 'wgpu-naga-bridge', 'wgpu-types']
    expected_source = f'git+{future_url}?rev={revision}#{revision}'
    for crate in upstream:
        one, = [pkg for pkg in packages if pkg['name'] == crate]
        if one['version'] != '30.0.2' or one['source'] != expected_source:
            raise RuntimeError(f'unexpected dependency identity: {one["id"]}')
        print(one['id'], file=log)
    subprocess.run(args + ['--locked', '--offline'], env=env, check=True, stdout=log, stderr=log)
