"""Contributor hygiene fixtures; no retail data or local machine paths."""
from pathlib import Path
import subprocess
import sys
import zipfile

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
import cloud_source as cloud


def test_maintainer_paths_removed_without_touching_runtime(tmp_path):
    subprocess.run(['git', 'init', '-q', tmp_path], check=True)
    runtime = tmp_path / 'upstream/runtime'
    runtime.mkdir(parents=True)
    (runtime / 'build.txt').write_bytes(b'source\r\n')
    doc = tmp_path / 'README.md'
    home = b'/ho' + b'me/reviewer/'
    profile = b'/mnt/c/' + b'Users/reviewer/'
    doc.write_bytes(home + b'agent-work-main/tools\r\n' + profile + b'Desktop\r\n')
    private = tmp_path / cloud.HANDOFF
    private.parent.mkdir()
    private.write_text('diagnostics never copied\n')
    subprocess.run(['git', '-C', tmp_path, 'add', '.'], check=True)
    cloud.stage_maintainer_paths(tmp_path)
    assert doc.read_bytes() == b'/opt/at1-workspace/tools\r\n/opt/at1-windows-profile/Desktop\r\n'
    assert (runtime / 'build.txt').read_bytes() == b'source\r\n'
    assert not private.exists()


@pytest.mark.parametrize(('name', 'data'), [
    (cloud.HANDOFF, b'not a source fixture'),
    ('tests/generated.dds', b'not real art'),
    ('docs/snapshots/renamed.txt', b'not a real capture'),
    ('notes.md', b'/ho' + b'me/reviewer/Downloads/private.dat'),
    ('fixtures/source.txt', b'mislabeled\0binary'),
    ('tests/retail-font.ttf', b'mislabeled'),
    ('notes.md', b'-----BEGIN OPENSSH ' + b'PRIVATE KEY-----'),
    ('.github/workflows/ci.yml', b'name: must-not-ship'),
    ('.github/notes.md', b'not an approved scoped instruction'),
    ('game-data/notes.md', b'not an approved scoped instruction'),
    ('game-data/boot.elf', b'not a real ELF'),
    ('game-data/AGENTS.md', b'mislabeled\0binary'),
])
def test_contributor_guard_refuses_unshareable_member(tmp_path, name, data):
    archive = tmp_path / 'candidate.zip'
    with zipfile.ZipFile(archive, 'w') as bundle:
        bundle.writestr(name, data)
    with pytest.raises(ValueError, match='archive member'):
        cloud.check_members(archive)


def test_contributor_guard_accepts_synthetic_config_and_platform_example(tmp_path):
    archive = tmp_path / 'candidate.zip'
    with zipfile.ZipFile(archive, 'w') as bundle:
        bundle.writestr('config/resource-pack.example.at1pack', 'AT1PACK1\n')
        bundle.writestr('docs/examples.md', 'Conventional Deck example: /home/deck/Games\n')
        bundle.writestr(cloud.CAPTION_FONT, b'\0synthetic font bytes')
        bundle.writestr('.github/AGENTS.md', '# CI instructions\n')
        bundle.writestr('game-data/AGENTS.md', '# Component instructions\n')
    cloud.check_members(archive)


def test_contributor_checkout_keeps_scoped_docs_and_only_caption_inputs(tmp_path):
    subprocess.run(['git', 'init', '-q', tmp_path], check=True)
    source = (
        '.github/AGENTS.md',
        'game-data/AGENTS.md',
        'localization/ru-opening/menu-labels.json',
        cloud.CAPTION_FONT,
        'localization/ru-opening/typeface/OFL.txt',
    )
    excluded = (
        '.github/workflows/ci.yml',
        '.github/notes.md',
        'game-data/notes.md',
        'game-data/game.elf',
        'localization/ru-opening/opening.at1ru',
        'localization/ru-opening/nemo.at1pack',
        'localization/ru-opening/typeface/unreviewed.ttf',
    )
    for name in (*source, *excluded):
        path = tmp_path / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text('fixture\n')
    subprocess.run(['git', '-C', tmp_path, 'add', '.'], check=True)
    subprocess.run(['git', '-C', tmp_path, '-c', 'user.name=Fixture', '-c', 'user.email=fixture@example.invalid',
                    'commit', '-qm', 'Fixture'], check=True)
    subprocess.run(['git', '-C', tmp_path, 'sparse-checkout', 'set', '--no-cone', '--stdin'],
                   input=cloud.SOURCE_CHECKOUT, check=True)
    assert all((tmp_path / name).is_file() for name in source)
    assert not any((tmp_path / name).exists() for name in excluded)
