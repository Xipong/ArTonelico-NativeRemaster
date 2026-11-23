"""Validate and bind the licensed font payload shared by build and export."""
from __future__ import annotations

import hashlib
import json
from pathlib import Path
import re
import shutil
from typing import NoReturn

CATALOG = 'assets/fonts/profiles.json'
READER = 'native/at1_font_profiles.hpp'
TOOL = 'tools/font_profiles.py'
MAX_BYTES = 32 * 1024
SHA = re.compile(r'[a-f0-9]{64}')
ID = re.compile(r'[a-z0-9-]{1,64}')
PATH = r'assets/fonts/(?:[A-Za-z0-9_-]+/)*[A-Za-z0-9_-]+'


def _error(reason: str) -> NoReturn:
    raise ValueError(f'{CATALOG}: {reason}')


def _unique(pairs):
    result = dict(pairs)
    if len(result) != len(pairs):
        _error('duplicate catalog key')
    return result


def members(data: bytes) -> dict[str, str | None]:
    """Return only the declared assets; license and font bytes are hash-pinned."""
    if not 0 < len(data) <= MAX_BYTES:
        _error('catalog size bound')
    try:
        doc = json.loads(data.decode('utf-8'), object_pairs_hook=_unique,
                         parse_constant=lambda _: _error('malformed JSON value'))
    except (ValueError, RecursionError) as e:
        _error(str(e))
    if (not isinstance(doc, dict) or doc.get('format') != 'artonelico-typography-profiles-v1'
            or doc.get('path_base') != 'project_root'):
        _error('unsupported catalog format/path_base')
    rows = doc.get('profiles')
    if not isinstance(rows, list) or not 1 <= len(rows) <= 32:
        _error('profile count bound')
    paths: dict[str, str | None] = {CATALOG: None}
    ids: set[str] = set()
    for p in rows:
        if not isinstance(p, dict):
            _error('profile must be an object')
        name, face = p.get('id'), p.get('family')
        if (not isinstance(name, str) or not ID.fullmatch(name) or name in ids
                or not isinstance(face, str) or not re.fullmatch(r'[ -~]{1,31}', face)
                or '\\' in face or '"' in face or p.get('italic') is not False):
            _error('invalid or duplicate profile id/family/italic')
        ids.add(name)
        for field, lo, hi in (('weight', 100, 900), ('em_height_px', 1, 24), ('baseline_from_tile_top_px', 0, 24)):
            value = p.get(field)
            if type(value) is not int or not lo <= value <= hi:
                _error('invalid ' + field)
        for key, hash_key, extension in (('file', 'sha256', 'ttf'), ('license_file', 'license_sha256', 'txt'),
                                          ('copyright_file', None, 'txt')):
            if hash_key is None and key not in p:
                continue
            path = p.get(key)
            pin = p.get(hash_key) if hash_key else None
            if not isinstance(path, str) or len(path) > 240 or not re.fullmatch(PATH + r'\.' + extension, path):
                _error('invalid ' + key)
            if hash_key and (not isinstance(pin, str) or not SHA.fullmatch(pin)):
                _error('missing or invalid ' + hash_key)
            if path in paths and paths[path] != pin:
                _error('conflicting asset bindings: ' + path)
            paths[path] = pin
    default = doc.get('default_profile')
    if not isinstance(default, str) or default not in ids:
        _error('default_profile is not present in profiles')
    return paths


def admit(root: Path) -> dict:
    """Build/source declarations may not redirect packaging through symlinks."""
    def regular(name):
        path = root / name
        if not path.is_file() or any(p.is_symlink() for p in (path, *path.parents) if root in p.parents):
            _error('missing or linked font asset: ' + name)
        return path

    with regular(CATALOG).open('rb') as stream:
        data = stream.read(MAX_BYTES + 1)
    result = {CATALOG: {'size': len(data), 'sha256': hashlib.sha256(data).hexdigest()}}
    for name, pin in members(data).items():
        if name == CATALOG:
            continue
        path = regular(name)
        with path.open('rb') as stream:
            sha = hashlib.file_digest(stream, 'sha256').hexdigest()
        size = path.stat().st_size
        if size <= 0 or (pin is not None and sha != pin):
            _error('font/license profile content drift: ' + name)
        result[name] = {'size': size, 'sha256': sha}
    return result


def install(root: Path, destination: Path, expected: dict):
    for name in expected:
        path = destination / name
        path.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(root / name, path)
    if admit(destination) != expected:
        _error('font payload changed during publication')
