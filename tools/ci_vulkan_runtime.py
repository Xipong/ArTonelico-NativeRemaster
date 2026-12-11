#!/usr/bin/env python3
"""Prepare official distro packages and verify the actual Vulkan 1.4 CI runtime."""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import platform
import re
import subprocess
import tempfile


PACKAGES = ('libvulkan1', 'mesa-vulkan-drivers', 'vulkan-tools',
            'vulkan-validationlayers', 'libx11-6', 'libx11-dev', 'xvfb', 'xauth')
RECEIPT = 'at1-vulkan-packages.json'


def install_from_ubuntu_archive(arguments: list[str]) -> None:
    """Recover from missing runner APT indexes using the signed Ubuntu archive."""
    release = platform.freedesktop_os_release()
    codename = release.get('VERSION_CODENAME', '')
    if release.get('ID') != 'ubuntu' or not re.fullmatch(r'[a-z][a-z0-9-]*', codename):
        raise RuntimeError('Cannot select the official Ubuntu archive for this runner')
    architecture = subprocess.check_output(['dpkg', '--print-architecture'], text=True).strip()
    if not re.fullmatch(r'[a-z0-9-]+', architecture):
        raise RuntimeError(f'Invalid APT architecture: {architecture}')
    archive = 'https://archive.ubuntu.com/ubuntu'
    security = 'https://security.ubuntu.com/ubuntu'
    if architecture not in ('amd64', 'i386'):
        archive = security = 'https://ports.ubuntu.com/ubuntu-ports'
    # Do not depend on add-apt-repository editing the runner's deb822 sources.
    # Keep signature verification and use only the installed release's pockets.
    with tempfile.TemporaryDirectory(prefix='at1-ubuntu-apt-') as temporary:
        sources = Path(temporary) / 'ubuntu.list'
        options = f'arch={architecture} signed-by=/usr/share/keyrings/ubuntu-archive-keyring.gpg'
        sources.write_text(
            f'deb [{options}] {archive} {codename} main universe\n'
            f'deb [{options}] {archive} {codename}-updates main universe\n'
            f'deb [{options}] {security} {codename}-security main universe\n',
            encoding='utf-8')
        apt = ['sudo', 'apt-get', '-o', f'Dir::Etc::sourcelist={sources}',
               '-o', 'Dir::Etc::sourceparts=-',
               '-o', 'APT::Get::List-Cleanup=false',
               '-o', 'Acquire::IndexTargets::deb::Packages::DefaultEnabled=true',
               '-o', 'Acquire::Retries=3']
        subprocess.run([*apt, 'update', '-qq', '-o', 'APT::Update::Error-Mode=any'], check=True)
        subprocess.run([*apt, *arguments], check=True)


def apt_install(arguments: list[str], *, refresh_first: bool = False) -> None:
    """Use the runner's configured sources, then recover with official sources."""
    apt = ['sudo', 'apt-get']
    if not refresh_first:
        try:
            subprocess.run([*apt, *arguments], check=True)
            return
        except subprocess.CalledProcessError:
            pass
    try:
        subprocess.run([*apt, 'update', '-qq', '-o', 'APT::Update::Error-Mode=any'], check=True)
        subprocess.run([*apt, *arguments], check=True)
    except subprocess.CalledProcessError:
        install_from_ubuntu_archive(arguments)


def prepare(root: Path, archives: Path) -> None:
    """Use APT's authenticated repositories, preserving a relocatable package cache."""
    (archives / 'partial').mkdir(parents=True, exist_ok=True)
    # Reinstall downloads the explicitly requested runtime even when the runner
    # already has it. Missing dependency packages are downloaded by APT as usual.
    # A runner can contain newer packages than its archive. Permit those older
    # downloads for this isolated extraction without downgrading the host.
    apt_install(['-o', f'Dir::Cache::archives={archives}',
                 '--no-install-recommends', '--download-only', '--allow-downgrades', '--reinstall', '-y',
                 'install', *PACKAGES])
    packages = sorted(archives.glob('*.deb'))
    if not packages:
        raise RuntimeError('APT did not provide the requested Vulkan runtime packages')
    root.mkdir(parents=True, exist_ok=True)
    versions = {}
    for package in packages:
        subprocess.run(['dpkg-deb', '--extract', str(package), str(root)], check=True)
        fields = subprocess.check_output(
            ['dpkg-deb', '--show', '--showformat=${Package}\t${Version}', str(package)],
            text=True).split('\t')
        versions[fields[0]] = fields[1]
    missing = set(PACKAGES) - versions.keys()
    if missing:
        raise RuntimeError(f'APT cache is missing explicitly requested packages: {sorted(missing)}')
    (root / RECEIPT).write_text(json.dumps(versions, sort_keys=True, indent=2) + '\n')


def install_shader_tools() -> None:
    """Provision the shader compiler and validator from Ubuntu's own archive."""
    apt_install(['install', '-y', '--no-install-recommends', 'glslang-tools', 'spirv-tools'],
                refresh_first=True)
    for executable in ('glslangValidator', 'spirv-val'):
        subprocess.run([executable, '--version'], check=True)


def runtime_environment(root: Path, runtime: Path, multiarch: str,
                        inherited: dict[str, str], validation_root: Path | None = None) -> dict[str, str]:
    root = root.resolve()
    runtime = runtime.resolve()
    if inherited.get('MESA_VK_VERSION_OVERRIDE'):
        raise RuntimeError('A Vulkan version override cannot qualify the CI device')
    libdir = root / 'usr/lib' / multiarch
    drivers = sorted((root / 'usr/share/vulkan/icd.d').glob('lvp_icd*.json'))
    drivers = [path for path in drivers if 'i686' not in path.name]
    if len(drivers) != 1:
        raise RuntimeError(f'Expected one native Lavapipe ICD in {root}, found {drivers}')
    icd = json.loads(drivers[0].read_text())
    original = Path(icd['ICD']['library_path'])
    library = root / original.relative_to('/') if original.is_absolute() else libdir / original
    validation_root = validation_root.resolve() if validation_root else root
    layers = validation_root / 'usr/share/vulkan/explicit_layer.d'
    validation_library = validation_root / 'usr/lib' / multiarch / 'libVkLayer_khronos_validation.so'
    required = [library, libdir / 'libvulkan.so.1',
                validation_library,
                layers / 'VkLayer_khronos_validation.json',
                root / 'usr/include/X11/Xlib.h', libdir / 'libX11.so']
    required += [root / 'usr/bin' / name for name in ('vulkaninfo', 'Xvfb', 'xvfb-run', 'xauth')]
    for path in required:
        if not path.is_file():
            raise RuntimeError(f'Incomplete Vulkan runtime: {path}')
    runtime.mkdir(mode=0o700, parents=True, exist_ok=True)
    runtime.chmod(0o700)
    icd['ICD']['library_path'] = str(library)
    driver = runtime / 'lvp.json'
    driver.write_text(json.dumps(icd) + '\n')
    validation = json.loads((layers / 'VkLayer_khronos_validation.json').read_text())
    validation['layer']['library_path'] = str(validation_library)
    relocated_layers = runtime / 'layers'
    relocated_layers.mkdir(exist_ok=True)
    (relocated_layers / 'VkLayer_khronos_validation.json').write_text(json.dumps(validation) + '\n')
    result = inherited.copy()
    for name, prefix in {
        'PATH': str(root / 'usr/bin'),
        'LD_LIBRARY_PATH': str(libdir),
        'LIBRARY_PATH': str(libdir),
        'CPATH': f'{root}/usr/include:{root}/usr/include/{multiarch}',
    }.items():
        result[name] = prefix + (':' + result[name] if result.get(name) else '')
    result.update(XDG_RUNTIME_DIR=str(runtime), VK_ICD_FILENAMES=str(driver),
                  VK_DRIVER_FILES=str(driver), VK_LAYER_PATH=str(relocated_layers))
    return result


def verify_summary(summary: str) -> dict:
    instance = re.search(r'^Vulkan Instance Version:\s*(\d+)\.(\d+)\.(\d+)', summary, re.M)
    devices = re.findall(r'^\s*apiVersion\s*=\s*(\d+)\.(\d+)\.(\d+)', summary, re.M)
    if instance is None or not devices:
        raise RuntimeError('vulkaninfo did not enumerate a loader and physical device')
    loader = tuple(map(int, instance.groups()))
    versions = [tuple(map(int, device)) for device in devices]
    if loader < (1, 4, 0) or any(version < (1, 4, 0) for version in versions):
        raise RuntimeError(f'Vulkan 1.4 is required: loader={loader}, devices={versions}')
    if not re.search(r'^\s*deviceType\s*=\s*PHYSICAL_DEVICE_TYPE_CPU\s*$', summary, re.M):
        raise RuntimeError('The selected Vulkan ICD did not enumerate a software device')
    return {'loader_api': loader, 'device_apis': versions}


def configure(root: Path, runtime: Path, multiarch: str,
              inherited: dict[str, str], validation_root: Path | None = None) -> tuple[dict[str, str], dict]:
    environment = runtime_environment(root, runtime, multiarch, inherited, validation_root)
    probe = subprocess.run([str(root.resolve() / 'usr/bin/vulkaninfo'), '--summary'],
                           env=environment, text=True, capture_output=True, timeout=30)
    print(probe.stdout, end='')
    (runtime / 'vulkan-summary.txt').write_text(probe.stdout + probe.stderr)
    if probe.returncode:
        raise RuntimeError(f'Vulkan runtime probe failed ({probe.returncode}): {probe.stderr}')
    result = verify_summary(probe.stdout)
    if validation_root is not None:
        layer = re.search(r'^VK_LAYER_KHRONOS_validation[ \t]+[^\n]*?\b(\d+\.\d+\.\d+)[ \t]+version[ \t]+\d+',
                          probe.stdout, re.M)
        if not layer or tuple(map(int, layer[1].split('.'))) < (1, 4, 363):
            raise RuntimeError('Vulkan validation layer 1.4.363 or newer was not enumerated')
        result['validation_layer_api'] = tuple(map(int, layer[1].split('.')))
    (runtime / 'vulkan-runtime.json').write_text(json.dumps(result, indent=2) + '\n')
    return environment, result


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('operation', choices=('prepare', 'configure', 'shader-tools'))
    parser.add_argument('--root', type=Path)
    parser.add_argument('--archives', type=Path)
    parser.add_argument('--runtime', type=Path)
    parser.add_argument('--sdk', type=Path)
    parser.add_argument('--validation-layer-root', type=Path)
    args = parser.parse_args()
    if args.operation == 'shader-tools':
        install_shader_tools()
        return
    if args.root is None or args.archives is None:
        parser.error('prepare/configure require --root and --archives')
    if args.operation == 'prepare':
        prepare(args.root, args.archives)
        return
    if args.runtime is None or args.sdk is None:
        parser.error('configure requires --runtime and --sdk')
    if not (args.root / RECEIPT).is_file():
        prepare(args.root, args.archives)
    multiarch = subprocess.check_output(['gcc', '-print-multiarch'], text=True).strip()
    environment, _ = configure(args.root, args.runtime, multiarch, dict(os.environ), args.validation_layer_root)
    environment['AT1_LINUX_VULKAN_ROOT'] = str(args.sdk.resolve())
    with open(os.environ['GITHUB_ENV'], 'a') as output:
        for name in ('AT1_LINUX_VULKAN_ROOT', 'XDG_RUNTIME_DIR', 'LD_LIBRARY_PATH',
                     'LIBRARY_PATH', 'CPATH', 'VK_ICD_FILENAMES', 'VK_DRIVER_FILES', 'VK_LAYER_PATH'):
            output.write(f'{name}={environment[name]}\n')
    with open(os.environ['GITHUB_PATH'], 'a') as output:
        output.write(str(args.root.resolve() / 'usr/bin') + '\n')


if __name__ == '__main__':
    main()
