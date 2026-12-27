"""Export a reviewed contributor revision and use the resulting kit after relocation."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import zipfile

import pytest


ROOT = Path(__file__).resolve().parents[2]


def test_export_relocate_and_verify_contributor_source(tmp_path):
    if not (ROOT / '.git').exists():
        pytest.skip('contributor export requires an actual Git checkout')
    checkout = tmp_path / 'checkout'
    subprocess.run(['git', 'clone', '--quiet', '--depth=1', ROOT.as_uri(), checkout], check=True)

    subprocess.run(['git', 'clone', '--quiet', '--no-checkout', ROOT / 'upstream/runtime/core',
                    checkout / 'upstream/runtime/core'], check=True)
    pin = subprocess.check_output(['git', '-C', checkout, 'rev-parse', 'HEAD:upstream/runtime/core'], text=True).strip()
    subprocess.run(['git', '-C', checkout / 'upstream/runtime/core', 'checkout', '--detach', pin], check=True)

    def revision():
        return subprocess.check_output(['git', '-C', checkout, 'rev-parse', 'HEAD'], text=True).strip()

    def export(destination):
        return subprocess.run([sys.executable, '-B', checkout / 'tools/cloud_source.py',
                               '--revision', revision(), '--destination', destination],
                              cwd=checkout, capture_output=True, text=True)

    archive = tmp_path / 'SOURCE.zip'
    published = export(archive)
    assert published.returncode == 0, published.stderr
    receipt = json.loads(published.stdout)
    digest = hashlib.sha256(archive.read_bytes()).hexdigest()
    assert (receipt['revision'], receipt['sha256']) == (revision(), digest)

    kit = tmp_path / 'unpacked kit with spaces'
    with zipfile.ZipFile(archive) as bundle:
        bundle.extractall(kit)
    shaders = Path('upstream/runtime/core/engine/vulkan/shaders')
    expected = {path.relative_to(checkout): path.read_bytes()
                for path in (checkout / shaders).rglob('*') if path.is_file()}
    assert expected
    assert expected == {path.relative_to(kit): path.read_bytes()
                        for path in (kit / shaders).rglob('*') if path.is_file()}
    env = dict(os.environ)
    env.pop('PYTHONPATH', None)
    verify = subprocess.run([sys.executable, '-B', 'tools/package_port.py', '--verify', archive],
                            cwd=kit, env=env, capture_output=True, text=True, check=True)
    assert json.loads(verify.stdout)['sha256'] == digest
    subprocess.run([sys.executable, '-B', 'tools/check_docs.py'], cwd=kit, env=env, check=True)

    assert export(archive).returncode != 0
    assert hashlib.sha256(archive.read_bytes()).hexdigest() == digest

    private = checkout / 'docs/unshareable.md'
    private.write_bytes(b'/ho' + b'me/reviewer/Downloads/private.dat\n')
    subprocess.run(['git', '-C', checkout, 'add', '--', 'docs/unshareable.md'], check=True)
    subprocess.run(['git', '-C', checkout, '-c', 'user.name=Fixture', '-c',
                    'user.email=fixture@example.invalid', 'commit', '-qm', 'Private fixture'], check=True)
    refused = tmp_path / 'refused.zip'
    result = export(refused)
    assert result.returncode != 0 and private.name in result.stderr
    assert not refused.exists()
