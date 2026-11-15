#!/usr/bin/env python3
"""Fingerprint and prepare an unmodified PS2 ISO/2048-byte BIN for this port.

Uses the pinned runtime's ISO9660 reader; extracts only the boot ELF and RPK inputs.
Never writes the image or accepts a PS2 Classic encrypted container as a disc.
"""
from __future__ import annotations

import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import re
import struct
import subprocess


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open('rb') as stream:
        for block in iter(lambda: stream.read(4 << 20), b''):
            digest.update(block)
    return digest.hexdigest()


def boot_program(config: bytes) -> str:
    text = config.decode('utf-8-sig')
    matches = re.findall(r'^\s*BOOT2\s*=\s*cdrom0:\\?([^\r\n;]+);1\s*$', text, re.M | re.I)
    if len(matches) != 1:
        raise ValueError('SYSTEM.CNF must name exactly one BOOT2 program')
    name = matches[0].strip().lstrip('\\/')
    if not re.fullmatch(r'[A-Z]{4}_\d{3}\.\d{2}', name, re.I):
        raise ValueError('unsupported BOOT2 name; refusing ambiguous or path-valued program')
    return name.upper()


def elf_header(path: Path) -> dict:
    with path.open('rb') as stream:
        header = stream.read(52)
    if len(header) != 52 or header[:7] != b'\x7fELF\x01\x01\x01':
        raise ValueError('expected little-endian ELF32')
    values = struct.unpack('<16sHHIIIIIHHHHHH', header)
    if values[2] != 8:
        raise ValueError('expected a MIPS executable')
    return {'machine': 'MIPS', 'entry': f'0x{values[4]:08x}', 'flags': f'0x{values[7]:08x}',
            'program_headers': values[10], 'section_headers': values[12],
            'sha256': sha256_file(path), 'size': path.stat().st_size}


def prepare(source: Path, runtime: Path, destination: Path, classification: str) -> dict:
    source = source.resolve(strict=True)
    runtime = runtime.resolve(strict=True)
    if source.suffix.lower() not in {'.iso', '.bin', '.img'}:
        raise ValueError('provide an unencrypted .iso or 2048-byte .bin/.img; use disc.py to normalize raw CD sectors')
    if destination.exists() and any(destination.iterdir()):
        raise ValueError('destination is not empty; preserve the existing source-bound revision')
    source_before = source.stat()
    module_path = runtime / 'scripts/disc.py'
    spec = importlib.util.spec_from_file_location('ps2_runtime_disc', module_path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    image = module.Image(str(source))
    try:
        files = list(image.files())
        index = {entry[0].upper(): entry for entry in files}
        if len(index) != len(files):
            raise ValueError('duplicate case-insensitive disc paths')
        for path, layer, sector, size in files:
            if sector * 2048 + size > source_before.st_size:
                raise ValueError('disc member extends past source image: ' + path)
        config = index.get('SYSTEM.CNF')
        if config is None:
            raise ValueError('SYSTEM.CNF not found')
        image.file.seek(config[2] * 2048)
        boot = boot_program(image.file.read(config[3]))
        wanted = ['SYSTEM.CNF', boot, 'RPK.BIN', 'MODULES/IOPRP300.IMG']
        # The prototype exports its resource index as RPK.ID; retail stores its index
        # elsewhere. Absence is recorded, not treated as a damaged retail image.
        optional = ['RPK.ID']
        wanted += [key for key in optional if key in index]
        missing = [key for key in wanted if key not in index]
        if missing:
            raise ValueError('required Ar tonelico files missing: ' + ', '.join(missing))
        destination.mkdir(parents=True, exist_ok=True)
        extracted = {}
        for key in wanted:
            entry = index[key]
            target = destination / entry[0]
            image.copy(entry, str(target))
            extracted[entry[0]] = {'size': entry[3], 'sector': entry[2], 'sha256': sha256_file(target)}
        source_hash = sha256_file(source)
        source_after = source.stat()
        if (source_before.st_size, source_before.st_mtime_ns) != (source_after.st_size, source_after.st_mtime_ns):
            raise ValueError('source image changed while preparing it')
        revision = subprocess.check_output(['git', '-C', str(runtime), 'rev-parse', 'HEAD'], text=True).strip()
        result = {
            'schema': 1, 'classification': classification,
            'serial': boot[:4] + '-' + boot[5:8] + boot[9:],
            'source': {'path': str(source), 'bytes': source_before.st_size, 'sha256': source_hash},
            'runtime': {'path': str(runtime), 'revision': revision, 'disc_reader_sha256': sha256_file(module_path)},
            'boot_program': boot, 'elf': elf_header(destination / boot), 'files': extracted,
            'optional_files_absent': [key for key in optional if key not in index],
            'filesystem': {'file_count': len(files), 'layers': [{'index': x.index, 'volume': x.volume,
                           'base_sector': x.base, 'sectors': x.sectors} for x in image.layers],
                           'trailing_bytes': source_before.st_size - image.layers[0].sectors * 2048},
            'inventory': [{'path': p, 'layer': layer.index, 'sector': sector, 'size': size}
                          for p, layer, sector, size in files],
        }
        (destination / 'input-manifest.json').write_text(json.dumps(result, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
        return result
    finally:
        image.file.close()


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source', type=Path, required=True)
    parser.add_argument('--runtime', type=Path, required=True)
    parser.add_argument('--destination', type=Path, required=True)
    parser.add_argument('--classification', choices=['prototype', 'retail'], required=True)
    args = parser.parse_args()
    try:
        result = prepare(args.source, args.runtime, args.destination, args.classification)
    except (ValueError, OSError) as error:
        parser.exit(1, str(error) + '\n')
    print(json.dumps({key: result[key] for key in ['classification', 'serial', 'boot_program', 'elf', 'filesystem']}, indent=2))
    print('Manifest:', args.destination / 'input-manifest.json')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
