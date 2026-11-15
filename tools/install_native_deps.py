#!/usr/bin/env python3
"""Install checksum-pinned, small Windows renderer/input dependencies for the port."""
from __future__ import annotations
import argparse
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import urllib.request
import zipfile

PACKAGES = [
    {'name': 'wgpu-native', 'version': 'v29.0.1.1',
     'url': 'https://github.com/gfx-rs/wgpu-native/releases/download/v29.0.1.1/wgpu-windows-x86_64-gnu-release.zip',
     'sha256': 'd471e3614733c1d4ddd61bfd19868356477d0d37bf531bf8c6cb64a7f579bd2a', 'prefix': ''},
    {'name': 'sdl2', 'version': '2.32.10',
     'url': 'https://github.com/libsdl-org/SDL/releases/download/release-2.32.10/SDL2-devel-2.32.10-mingw.zip',
     'sha256': 'f15cff5fca62ec9381a016ef1d42a95c638cd72d2f226ba5781c76fe43dbd1ac',
     'prefix': 'SDL2-2.32.10/x86_64-w64-mingw32/'},
]


def install(root: Path) -> None:
    if not os.environ.get('AGENT_RUN_DIR'):
        raise RuntimeError('run through agent-storage; downloads are temporary')
    for package in PACKAGES:
        target = root / package['name']
        receipt = target / 'install-receipt.json'
        if target.exists():
            if receipt.exists() and json.loads(receipt.read_text())['archive_sha256'] == package['sha256']:
                print('Already installed:', target)
                continue
            raise RuntimeError('refusing to overwrite an unbound dependency: ' + str(target))
        archive_path = Path(os.environ['AGENT_RUN_DIR']) / (package['name'] + '.zip')
        print('Downloading', package['url'], flush=True)
        urllib.request.urlretrieve(package['url'], archive_path)
        actual = hashlib.sha256(archive_path.read_bytes()).hexdigest()
        if actual != package['sha256']:
            raise RuntimeError('archive checksum mismatch for ' + package['name'])
        with zipfile.ZipFile(archive_path) as archive:
            entries = [entry for entry in archive.infolist() if not entry.is_dir() and
                       (not package['prefix'] or entry.filename.startswith(package['prefix']))]
            total = sum(entry.file_size for entry in entries)
            if total > 512 * 1024 * 1024:
                raise RuntimeError('unexpectedly large dependency; stop before installation')
            for entry in entries:
                relative = entry.filename[len(package['prefix']):]
                path = PurePosixPath(relative)
                if path.is_absolute() or '..' in path.parts or ':' in relative or '\\' in relative:
                    raise RuntimeError('unsafe dependency archive member')
            target.mkdir(parents=True)
            files = []
            for entry in entries:
                relative = entry.filename[len(package['prefix']):]
                output = target / relative
                output.parent.mkdir(parents=True, exist_ok=True)
                data = archive.read(entry)
                output.write_bytes(data)
                files.append({'path': relative, 'size': len(data), 'sha256': hashlib.sha256(data).hexdigest()})
        receipt.write_text(json.dumps({'name': package['name'], 'version': package['version'],
                                      'url': package['url'], 'archive_sha256': actual,
                                      'installed_bytes': total, 'files': files}, indent=2) + '\n')
        print('Installed:', target, 'bytes:', total, flush=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, required=True)
    install(parser.parse_args().root.resolve())
