#!/usr/bin/env python3
"""Seal or check the CI-only HAL handoff before any consumer uses it."""
import argparse
import ctypes
import hashlib
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
from build_vulkan_hal import source_binding

def digest(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()

def verify(sdk, *, seal=False):
    sdk = sdk.resolve(strict=True)
    receipt = json.loads((sdk / 'build-receipt.json').read_text())
    static = sdk / 'lib/libat1_vulkan_hal.a'
    shared = sdk / 'lib/libat1_vulkan_hal.so'
    sources = source_binding(ROOT)
    if (receipt.get('implementation') != 'at1-vulkan-hal'
            or receipt.get('target') is not None
            or receipt.get('cargo_lock_sha256') != sources['native/hal/Cargo.lock']
            or receipt.get('sources') != sources
            or receipt.get('library_sha256') != digest(static)):
        raise ValueError('HAL SDK source or static archive binding drift')
    for name, sha in sources.items():
        if name.startswith('native/hal/include/'):
            if digest(sdk / name.removeprefix('native/hal/')) != sha:
                raise ValueError('HAL declaration binding drift: ' + name)
    shared_digest = digest(shared)
    binding = sdk / 'shared.sha256'
    if seal:
        binding.write_text(shared_digest + '\n')
    elif binding.read_text().strip() != shared_digest:
        raise ValueError('HAL shared library binding drift')
    if ctypes.CDLL(str(shared)).at1HalAbiVersion() != 3:
        raise ValueError('unexpected HAL ABI')

if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('sdk', type=Path)
    parser.add_argument('--seal', action='store_true')
    args = parser.parse_args()
    verify(args.sdk, seal=args.seal)
