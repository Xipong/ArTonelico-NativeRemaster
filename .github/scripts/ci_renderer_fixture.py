#!/usr/bin/env python3
"""Seal or check the CI-only Vulkan handoff before any consumer uses it."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
from build_vulkan import cache_lock, source_binding

def digest(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()

def build_tests(sdk, target_dir):
    with cache_lock(target_dir):
        _build_tests(sdk, target_dir)

def _build_tests(sdk, target_dir):
    # Reuse the production crate and dependency cache. The test executable is
    # sealed with the SDK so GPU shards need neither Cargo nor another build.
    staged = target_dir / 'crate-source'
    sources = source_binding(ROOT)
    receipt = json.loads((sdk / 'build-receipt.json').read_text())
    if source_binding(staged) != sources or receipt.get('sources') != sources:
        raise ValueError('Vulkan test source binding drift before compilation')
    manifest = staged / 'upstream/runtime/core/engine/vulkan/Cargo.toml'
    result = subprocess.run([
        'cargo', 'test', '--manifest-path', str(manifest), '--locked', '--release', '--features', 'shader-fixtures',
        '--lib', '--no-run', '--message-format=json', '--target-dir', str(target_dir),
    ], text=True, capture_output=True)
    print(result.stderr, end='', file=sys.stderr)
    artifacts = [json.loads(line) for line in result.stdout.splitlines() if line.strip()]
    for item in artifacts:
        if item.get('reason') == 'compiler-message':
            rendered = item.get('message', {}).get('rendered')
            if rendered:
                print(rendered, end='', file=sys.stderr)
    result.check_returncode()
    if source_binding(staged) != sources or source_binding(ROOT) != sources:
        raise ValueError('Vulkan test sources changed during compilation')
    binaries = [Path(item['executable']) for item in artifacts
                if item.get('reason') == 'compiler-artifact'
                and item.get('profile', {}).get('test') and item.get('executable')
                and item.get('target', {}).get('name') == 'at1_vulkan']
    if len(binaries) != 1:
        raise ValueError(f'expected one Vulkan test executable, found {binaries}')
    destination = sdk / 'bin/at1-vulkan-tests'
    destination.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(binaries[0], destination)

def verify(sdk, *, seal=False):
    sdk = sdk.resolve(strict=True)
    receipt = json.loads((sdk / 'build-receipt.json').read_text())
    static = sdk / 'lib/libat1_vulkan.a'
    shared = sdk / 'lib/libat1_vulkan.so'
    sources = source_binding(ROOT)
    if (receipt.get('implementation') != 'at1-vulkan'
            or receipt.get('target') is not None
            or receipt.get('cargo_lock_sha256') != sources['upstream/runtime/core/engine/vulkan/Cargo.lock']
            or receipt.get('sources') != sources
            or receipt.get('library_sha256') != digest(static)):
        raise ValueError('Vulkan SDK source or static archive binding drift')
    for name, sha in sources.items():
        if name.startswith('upstream/runtime/core/engine/vulkan/include/'):
            if digest(sdk / name.removeprefix('upstream/runtime/core/engine/vulkan/')) != sha:
                raise ValueError('Vulkan declaration binding drift: ' + name)
    shared_digest = digest(shared)
    binding = sdk / 'shared.sha256'
    if seal:
        binding.write_text(shared_digest + '\n')
    elif binding.read_text().strip() != shared_digest:
        raise ValueError('Vulkan shared library binding drift')
    test_digest = digest(sdk / 'bin/at1-vulkan-tests')
    test_binding = sdk / 'tests.sha256'
    if seal:
        test_binding.write_text(test_digest + '\n')
    elif test_binding.read_text().strip() != test_digest:
        raise ValueError('Vulkan test executable binding drift')

if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('sdk', type=Path)
    parser.add_argument('--seal', action='store_true')
    parser.add_argument('--test-target-dir', type=Path)
    args = parser.parse_args()
    if args.test_target_dir:
        if not args.seal:
            parser.error('--test-target-dir requires --seal')
        build_tests(args.sdk.resolve(), args.test_target_dir.resolve())
    verify(args.sdk, seal=args.seal)
