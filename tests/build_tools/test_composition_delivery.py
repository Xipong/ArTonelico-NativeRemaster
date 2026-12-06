"""Complete producer closure in shipped native SOURCE and PLAYER inventories.

Set AT1_COMPOSED_SOURCE_ROOT to a private validated composition stage directory
to exercise relocated snapshot APIs against actual composed AOT, without
shipping, regenerating or modifying that code. AT1_ELF supplies its retail ELF.
AT1_LABEL_PREDECESSOR can select a separately generated final audio stage.
"""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import hashlib
import json
import os
import subprocess
import zipfile

import pytest
import test_package_port as ep
from test_native_build_inputs import source_export, args as source_args, rewrite_archive

ROOT = Path(__file__).resolve().parents[2]


def test_relocated_actual_composed_snapshots(source_export, tmp_path):
    stage_root = os.environ.get('AT1_COMPOSED_SOURCE_ROOT')
    elf = Path(os.environ.get('AT1_ELF', ROOT/'game-data/boot.elf'))
    if not stage_root or not elf.is_file():
        pytest.skip('explicit composed AOT stages and verified retail ELF required')
    label_stage = Path(os.environ.get('AT1_LABEL_PREDECESSOR', Path(stage_root)/'composition-audio'))
    if not label_stage.is_dir():
        pytest.skip('actual composed audio predecessor required')
    case = source_export
    ep.port.export(source_args(case))
    relocated = tmp_path/'relocated source with spaces'
    with zipfile.ZipFile(case.destination) as archive:
        archive.extractall(relocated)
    digest = hashlib.sha256(elf.read_bytes()).hexdigest()
    for tool, stage in [('name_text', Path(stage_root) / 'composition-ui_text'),
                        ('resource', Path(stage_root) / 'composition-name_text'),
                        ('texture_label', label_stage)]:
        binding = tmp_path / f'{tool}.json'
        result = subprocess.run([sys.executable, '-B', relocated / f'tools/instrument_{tool}_units.py',
                                 'snapshot', '--input', stage.resolve(), '--elf', elf.resolve(),
                                 '--binding', binding], cwd=relocated, capture_output=True, text=True)
        assert result.returncode == 0, result.stderr
        assert json.loads(binding.read_text())['elf_sha256'] == digest

def test_source_archive_rejects_missing_or_changed_resource_importer(source_export):
    case = source_export
    ep.port.export(source_args(case))
    assert ep.port.verify_archive(case.destination)['kind'] == 'source'
    name = 'tools/install_rpk_assets.py'
    for damaged in (None, b'# changed but rehashed\n'):
        with pytest.raises(ValueError, match='binding|mismatch|inventory|missing'):
            ep.port.verify_archive(rewrite_archive(case, {name: damaged}))
