"""Inspect retail typography with the published command and its manifest files."""
import json
import os
from pathlib import Path
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[2]
TOOL = ROOT / 'tools/inspect_battle_typography_sources.py'
ELF = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
EXTENT = '2274371ef3cb1ed2f320950b87552738709c7bd284e5c0a2dce9097a8590a15e'


def test_typography_audit_rejects_unverified_game(tmp_path):
    elf = tmp_path / 'game.elf'
    for data in (b'', b'\x7fELF', bytes(9974324)):
        elf.write_bytes(data)
        result = subprocess.run([sys.executable, TOOL, '--elf', elf],
                                text=True, capture_output=True, timeout=20)
        assert result.returncode != 0 and 'ELF' in result.stderr
        assert not result.stdout


def test_verify_battle_atlas_manifest(tmp_path):
    if not os.getenv('AT1_ELF'):
        pytest.skip('set AT1_ELF to audit the reference battle atlas')
    elf = Path(os.environ['AT1_ELF']).resolve(strict=True)
    source = {'root_ordinal': 2355, 'member_ordinal': 11, 'root_name': 'fpack/battle.fp',
              'member_name': 'res/TIM/battle/AT_BATTLE.tm2.lzr', 'extent_sha256': EXTENT,
              'extent_offset': 1256851456, 'extent_size': 10267}
    manifest = tmp_path / 'manifest.json'
    variants = {'elf_sha256': ELF, 'textures': [{'source': source}] * 2}
    args = [sys.executable, TOOL, '--elf', elf, '--localization-manifest', manifest]
    manifest.write_text(json.dumps(variants))
    proc = subprocess.run(args, text=True, capture_output=True, timeout=30)
    assert proc.returncode == 0, proc.stderr
    report = json.loads(proc.stdout)['localization_manifest']
    assert report['replacement_variants'] == 2 and not report['original_pixels_verified']
    for key in ('extent_sha256', 'extent_offset', 'extent_size', 'member_name', 'root_name'):
        invalid = {'elf_sha256': ELF, 'textures': [{'source': {**source, key: 'different'}}]}
        manifest.write_text(json.dumps(invalid))
        proc = subprocess.run(args, text=True, capture_output=True, timeout=30)
        assert proc.returncode != 0 and not proc.stdout
