"""Apply relocated instrumenters to composed retail input and reject stale snapshots."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[1]


@pytest.mark.parametrize('role,predecessor', [
    ('ui_text', 'battle_pointer'),
    ('name_text', 'ui_text'),
    ('texture_label', 'authored_effect'),
])
def test_actual_snapshot_apply_rejects_changed_sources_and_preserves_aot(tmp_path, role, predecessor):
    stage_root = os.environ.get('AT1_SNAPSHOT_STAGES')
    elf = os.environ.get('AT1_ELF')
    if not stage_root or not elf:
        pytest.skip('requires actual composed AOT stages and their ELF')
    project = tmp_path / 'relocated project'
    for folder in ('tools', 'config', 'native'):
        shutil.copytree(ROOT / folder, project / folder, ignore=shutil.ignore_patterns('__pycache__'))
    source = Path(stage_root) / ('composition-' + predecessor)
    expected = Path(stage_root) / ('composition-' + role)
    script = project / f'tools/instrument_{role}_units.py'
    binding = tmp_path / 'binding.json'
    output = tmp_path / 'output'

    def command(operation, *args):
        return subprocess.run([sys.executable, '-B', script, operation, '--input', source,
                               '--elf', elf, '--binding', binding, *args], cwd=project,
                              capture_output=True, text=True, timeout=180)

    result = command('snapshot')
    assert result.returncode == 0, result.stderr
    assert json.loads(binding.read_text())['elf_sha256'] == hashlib.sha256(Path(elf).read_bytes()).hexdigest()
    result = command('apply', '--output', output)
    assert result.returncode == 0, result.stderr
    files = {p.name for p in expected.glob('*.cpp')}
    assert files and {p.name for p in output.glob('*.cpp')} == files
    for name in files:
        assert (output / name).read_bytes() == (expected / name).read_bytes(), name

    with script.open('ab') as modified:
        modified.write(b'\n# locally changed producer\n')
    refused = tmp_path / 'refused'
    result = command('apply', '--output', refused)
    assert result.returncode != 0 and not refused.exists()
