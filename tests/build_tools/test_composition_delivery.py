"""The exported SOURCE contains the complete native compiler closure."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import hashlib
import json
import os
import shutil
import subprocess
import zipfile

import pytest
import test_package_port as ep
from test_native_build_inputs import source_export, args as source_args, rewrite_archive, snapshots

ROOT = Path(__file__).resolve().parents[2]


def test_relocated_source_compiles_actual_admitted_raw(source_export, tmp_path, raw_aot):
    elf = Path(os.environ['AT1_ELF'])
    case = source_export
    # This executable closure witness needs real runtime owners; the shared
    # packaging fixture deliberately substitutes several source files.
    for folder in ('tools', 'native', 'config', 'assets', 'licenses', 'upstream/runtime'):
        shutil.copytree(ROOT / folder, case.project / folder, dirs_exist_ok=True,
                        ignore=shutil.ignore_patterns('__pycache__', '.git'))
    snapshots(case)
    ep.port.export(source_args(case))
    relocated = tmp_path / 'relocated source with spaces'
    with zipfile.ZipFile(case.destination) as archive:
        archive.extractall(relocated)
    output = tmp_path / 'native-product'
    result = subprocess.run([sys.executable, '-B', relocated / 'tools/native_compilation.py',
                             '--input', raw_aot.resolve(), '--elf', elf.resolve(), '--output', output,
                             '--translator', os.environ['AT1_TRANSLATOR'], '--entries', os.environ['AT1_ENTRIES']],
                            cwd=relocated, capture_output=True, text=True, timeout=180)
    assert result.returncode == 0, result.stdout + result.stderr
    record = json.loads((output / 'at1-native-compilation.json').read_text())
    assert record['raw']['inputs']['elf'] == hashlib.sha256(elf.read_bytes()).hexdigest()
    from native_compilation_fixture import compilation
    expected = compilation(raw=raw_aot, elf=elf)
    assert record['output'] == expected.record['output']
    assert {path.name for path in output.iterdir()} == {*expected.files, 'at1-native-compilation.json'}


def test_source_archive_rejects_missing_or_changed_resource_importer(source_export):
    case = source_export
    ep.port.export(source_args(case))
    assert ep.port.verify_archive(case.destination)['kind'] == 'source'
    name = 'tools/install_rpk_assets.py'
    for damaged in (None, b'# changed but rehashed\n'):
        with pytest.raises(ValueError, match='binding|mismatch|inventory|missing'):
            ep.port.verify_archive(rewrite_archive(case, {name: damaged}))
